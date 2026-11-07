#!/usr/bin/env python3
# SPDX-License-Identifier: BSL-1.0
# Copyright 2026, Nick Kennedy
"""Launch the isolated constrained host with one recorded Vulkan ICD and xrizer.
Requires native Steam running/signed in. --no-xr-runtime is a bounded headless
startup diagnostic: the explicit invalid runtime override prevents Monado load.
"""
import argparse
import json
import hashlib
import shutil
import os
from pathlib import Path
import signal
import subprocess
import time
import xml.etree.ElementTree as ET

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--root',type=Path,required=True)
parser.add_argument('--libs',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True)
parser.add_argument('--driver',choices=['moltenvk','kosmickrisp'],default='moltenvk')
parser.add_argument('--icd',type=Path)
parser.add_argument('--extended-dynamic-state3', choices=['auto','enabled','disabled'], default='auto',
                    help="auto uses Alyx's disable switch for MoltenVK: its color-write-mask feature is unsupported")
parser.add_argument('--host',type=Path,default=Path('/private/tmp/alyx-constrained-host-build/alyx_host'))
parser.add_argument('--xrizer',type=Path,default=Path('/private/tmp/xrizer-dual-vulkan'))
parser.add_argument('--xrizer-library',type=Path,help='explicit native xrizer library; default retains the working debug build')
parser.add_argument('--foveation-trace',action='store_true',help='observe strict Vulkan FDM and OpenVR capability calls; requires matching trace builds')
parser.add_argument('--gpu-timing',action='store_true',help='opt-in native Vulkan timestamp feedback; requires matching xrizer build')
parser.add_argument('--timeline-handoff',action='store_true',help='opt-in timeline profile; requires matching host and xrizer candidate builds')
parser.add_argument('--api-trace',action='store_true',help='capture optional xrizer API wall durations, not GPU time')
parser.add_argument('--openxr-loader',type=Path,default=Path('/Users/nickkennedy/Code/OpenXR-SDK/build/macos/src/loader/Release/libopenxr_loader.dylib'))
parser.add_argument('--sample-locations-compat', choices=['auto','enabled','disabled'], default='auto',
                    help='auto enables the supported sample-location command for MoltenVK with the state3 fallback')
runtime=parser.add_mutually_exclusive_group(required=True)
runtime.add_argument('--runtime-json',type=Path)
runtime.add_argument('--no-xr-runtime',action='store_true')
def positive_memory(value):
    number=int(value)
    if not 0<number<=2147483647:
        raise argparse.ArgumentTypeError('memory MiB must be between 1 and 2147483647')
    return number
parser.add_argument('--memory-mb',type=positive_memory,
                    help='guest RAM budget in MiB; default is host physical RAM (runtime caps overrides to host RAM)')
parser.add_argument('--timeout',type=int,default=120,help='seconds before the game is stopped; 0 for no limit')
parser.add_argument('--dry-run',action='store_true')
parser.add_argument('--refresh-rate',type=int,choices=[90,120],
                    help='ask Monado for this display rate at session start (XR_FB_display_refresh_rate); needs an xrizer build with XRIZER_DISPLAY_REFRESH_RATE')
parser.add_argument('--fidelity-table',type=Path,
                    help="vr_fidelity_levels_override.csv to use for this run only; the game root's own table is put back at exit")
parser.add_argument('engine_args',nargs=argparse.REMAINDER)
args=parser.parse_args()
assert args.timeout>=0
for name in ['root','libs','host','xrizer','openxr_loader']:
    setattr(args,name,getattr(args,name).resolve(strict=True))
args.output=args.output.resolve()
assert not args.output.exists(), 'output must be new'
assert '"' not in str(args.output) and '\\' not in str(args.output)
assert (args.root/'clone-manifest.json').is_file(), 'use the isolated cloned root'
assert (args.libs/'libraries.json').is_file()
vrclient=(args.xrizer_library or args.xrizer/'target/debug/libxrizer.dylib').resolve(strict=True);assert vrclient.is_file()
backend=args.xrizer/'tools/macos/run-vulkan-backend.py';assert backend.is_file()
if args.foveation_trace:
    if b'OpenVR foveation trace:' not in vrclient.read_bytes():
        parser.error('--foveation-trace requires the foveation-observation xrizer build')
    if b'fdm-observe schema=1' not in args.host.read_bytes():
        parser.error('--foveation-trace requires the strict observation host build')
if args.gpu_timing and b'Vulkan application GPU timing enabled:' not in vrclient.read_bytes():
    parser.error('--gpu-timing requires the Vulkan GPU timing xrizer candidate')
if args.timeline_handoff:
    if b'Alyx timeline compatibility:' not in args.host.read_bytes():
        parser.error('--timeline-handoff requires the timeline-profile host build')
    if b'Vulkan temporary device: supported timelineSemaphore enabled' not in vrclient.read_bytes():
        parser.error('--timeline-handoff requires the timeline-profile xrizer build')
if args.refresh_rate and b'XRIZER_DISPLAY_REFRESH_RATE' not in vrclient.read_bytes():
    parser.error('--refresh-rate requires an xrizer build with XRIZER_DISPLAY_REFRESH_RATE (run-alyx --optimized)')
if args.runtime_json:args.runtime_json=args.runtime_json.resolve(strict=True)
fidelity_target=args.root/'game/hlvr/vr_fidelity_levels_override.csv'
if args.fidelity_table:
    args.fidelity_table=args.fidelity_table.resolve(strict=True)
    if not args.fidelity_table.read_text().startswith('hlvr,'):
        parser.error('--fidelity-table is not a vr_fidelity_levels_override.csv')
extra=args.engine_args[1:] if args.engine_args[:1]==['--'] else args.engine_args
# Monado resolves its IPC directory from XDG_RUNTIME_DIR, then (on macOS)
# XDG_CACHE_HOME/monado, then HOME/Library/Caches/monado. Capture the native
# environment before isolating game caches; otherwise XPC starts the normal
# service but this process looks for its socket inside the game's private cache.
if 'XDG_RUNTIME_DIR' in os.environ:
    native_runtime_dir=os.environ['XDG_RUNTIME_DIR']
elif 'XDG_CACHE_HOME' in os.environ:
    native_runtime_dir=os.environ['XDG_CACHE_HOME']+'/monado'
else:
    native_runtime_dir=str(Path.home()/'Library/Caches/monado')
# Klepton's default 6GiB identity targets Android games. Native Alyx should
# discover this Mac's memory instead. Keep the runtime's host cap and actual
# process-footprint/pressure accounting; this only selects its existing budget.
if args.memory_mb is None:
    try:
        physical_bytes=int(subprocess.check_output(
            ['/usr/sbin/sysctl','-n','hw.memsize'],text=True,stderr=subprocess.PIPE).strip())
        if physical_bytes<1048576:raise ValueError('invalid host RAM')
        memory_mb=physical_bytes//1048576
    except (OSError,ValueError,subprocess.CalledProcessError) as error:
        parser.error('cannot read host RAM; supply --memory-mb explicitly: '+str(error))
    memory_source='hw.memsize'
else:
    memory_mb=args.memory_mb
    memory_source='explicit'
settings={
 'XDG_RUNTIME_DIR':native_runtime_dir,
 'VERANTYX_GUEST_HOME':str(args.output/'state/guest-home'),
 'VERANTYX_OPENVR_ROOT':str(args.output/'state/openvr'),
 'VERANTYX_REQUIRE_STEAM':'1',
 'XRIZER_VRCLIENT':str(vrclient),
 'XRIZER_API_TRACE':str(args.output/'xrizer-api.csv') if args.api_trace else '',
 'XRIZER_OPENXR_LOADER':str(args.openxr_loader),
 'XR_RUNTIME_JSON':str(args.runtime_json or args.output/'deliberately-unavailable-openxr.json'),
 'XDG_CACHE_HOME':str(args.output/'cache'),
 'XDG_CONFIG_HOME':str(args.output/'config'),
 'FONTCONFIG_FILE':str(args.output/'config/fonts.conf'),
 'FONTCONFIG_PATH':str(args.output/'config'),
 'KL_VK_FOVEATION_TRACE':'1',
 'KL_VK_FOVEATION_OBSERVE':'1' if args.foveation_trace else '0',
 'XRIZER_FOVEATION_TRACE':'1' if args.foveation_trace else '0',
 'XRIZER_VULKAN_GPU_TIMING':'1' if args.gpu_timing else '0',
 'XRIZER_GPU_TIMING_TRACE':str(args.output/'xrizer-gpu.csv') if args.gpu_timing else '',
 'KL_VK_TIMELINE_COMPAT':'1' if args.timeline_handoff else '0',
 'XRIZER_MACOS_TIMELINE_HANDOFF':'1' if args.timeline_handoff else '0',
 'OXR_DEBUG_FORCE_TIMELINE_SEMAPHORES':'1' if args.timeline_handoff else '0',
 'KL_MEM_TOTAL_MB':str(memory_mb),
 'ALYX_RESULT_FILE':str(args.output/'engine-result.log'),
}
# Admit this opt-in hang diagnostic explicitly; other inherited KL_* flags
# remain stripped. Include it in the manifest so a capture proves it was set.
if os.environ.get('KL_TRACE_CONDDUMP') in ('0', '1'):
 settings['KL_TRACE_CONDDUMP']=os.environ['KL_TRACE_CONDDUMP']
if 'KL_FAULT_WAIT' in os.environ:
 if os.environ['KL_FAULT_WAIT'] not in ('0', '1'):
  parser.error('KL_FAULT_WAIT must be 0 or 1')
 settings['KL_FAULT_WAIT']=os.environ['KL_FAULT_WAIT']
if 'KL_FAULT_PEEK' in os.environ:
 try: fault_peek=int(os.environ['KL_FAULT_PEEK'])
 except ValueError: parser.error('KL_FAULT_PEEK must be an integer from 16 to 512')
 if not 16<=fault_peek<=512 or fault_peek%16:
  parser.error('KL_FAULT_PEEK must be a multiple of 16 from 16 to 512')
 settings['KL_FAULT_PEEK']=str(fault_peek)
if args.refresh_rate:settings['XRIZER_DISPLAY_REFRESH_RATE']=str(args.refresh_rate)
command=['python3',str(backend),'--driver',args.driver,'--output',str(args.output/'backend')]
if args.icd:command+=['--icd',str(args.icd.resolve(strict=True))]
disable_state3=(args.extended_dynamic_state3=='disabled' or
                (args.extended_dynamic_state3=='auto' and args.driver=='moltenvk'))
sample_compat=(args.sample_locations_compat=='enabled' or
               (args.sample_locations_compat=='auto' and args.driver=='moltenvk' and disable_state3))
settings['KL_VK_SAMPLE_LOCATIONS_COMPAT']='1' if sample_compat else '0'
engine_options=['-vulkan_disable_ext_dynamic_state_3'] if disable_state3 else []
# Log Alyx's fidelity choices (level, GPU time, reason) to the console log.
engine_options+=['+vr_fidelity_level_spew','1']
command+=['--',str(args.host),'--run-constrained','--libdir',str(args.libs),'--game',str(args.root),
          '--','-vr','-steam','-vulkan','-nowindow','-console',*engine_options,'+map','startup',*extra]
binaries={'host':args.host,'xrizer':vrclient,'openxr_loader':args.openxr_loader,
          'engine':args.root/'game/bin/linuxsteamrtarm64/libengine2.so'}
if args.runtime_json:
    data=json.loads(args.runtime_json.read_text())
    library=Path(data['runtime']['library_path'])
    if not library.is_absolute():library=args.runtime_json.parent/library
    binaries['monado_runtime']=library.resolve(strict=True)
manifest={'guest_memory_mb_requested':memory_mb,'guest_memory_source':memory_source,'command':command,'environment':settings,'timeout':args.timeout,'headless':args.no_xr_runtime,
          'extended_dynamic_state3_disabled':disable_state3,
          'sample_locations_compat':sample_compat,
          'timeline_handoff':args.timeline_handoff,
          'measured_gpu_timing':args.gpu_timing,
          'foveation_observation':args.foveation_trace,
          'fidelity_table':str(args.fidelity_table or fidelity_target),
          'fidelity_table_sha256':hashlib.sha256((args.fidelity_table or fidelity_target).read_bytes()).hexdigest() if (args.fidelity_table or fidelity_target).is_file() else None,
          'binaries':{name:{'path':str(path),'sha256':hashlib.sha256(path.read_bytes()).hexdigest()} for name,path in binaries.items()}}
if args.dry_run:
 print(json.dumps(manifest,indent=2));raise SystemExit(0)
args.output.mkdir(parents=True,exist_ok=False)
for name in ['state/guest-home','state/openvr','cache/fontconfig','config']:(args.output/name).mkdir(parents=True,exist_ok=True)
# Read system fonts without copying them or writing a user's font cache.
fontconfig=ET.Element('fontconfig')
ET.SubElement(fontconfig,'dir').text='/System/Library/Fonts'
ET.SubElement(fontconfig,'cachedir').text=str(args.output/'cache/fontconfig')
ET.ElementTree(fontconfig).write(settings['FONTCONFIG_FILE'],encoding='utf-8',xml_declaration=True)
env={k:v for k,v in os.environ.items() if not k.startswith(('KL_','VERANTYX_','MVK_CONFIG_'))}
env.update(settings)
started=time.time()
manifest['started_unix']=started
(args.output/'launch-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
fidelity_backup=args.output/'state/vr_fidelity_levels_override.csv.original'
if args.fidelity_table:
 shutil.copy2(args.fidelity_table,args.output/'vr_fidelity_levels_override.csv')
 if fidelity_target.exists():shutil.copy2(fidelity_target,fidelity_backup)
 shutil.copy2(args.fidelity_table,fidelity_target)
try:
 with (args.output/'launcher.log').open('w') as log:
  child=subprocess.Popen(command,cwd=args.root,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
  try:
   code=child.wait(timeout=args.timeout or None)
  except (subprocess.TimeoutExpired,KeyboardInterrupt) as error:
   os.killpg(child.pid,signal.SIGTERM)
   try:child.wait(timeout=5)
   except subprocess.TimeoutExpired:os.killpg(child.pid,signal.SIGKILL);child.wait()
   code=124 if isinstance(error,subprocess.TimeoutExpired) else 130
finally:
 if args.fidelity_table:
  if fidelity_backup.exists():shutil.copy2(fidelity_backup,fidelity_target)
  else:fidelity_target.unlink(missing_ok=True)
log=args.output/'backend/run.log'
text=log.read_text(encoding='utf-8',errors='replace') if log.is_file() else ''
checkpoint='ERROR_RUNTIME_UNAVAILABLE' in text
manifest.update(exit_code=code,elapsed_seconds=time.time()-started,
                source2_entry_observed='Source2Main(' in text,
                openxr_unavailable_observed=checkpoint)
if args.no_xr_runtime and code==0 and not checkpoint:
    code=1;manifest['diagnostic_error']='startup ended without reaching the disabled OpenXR checkpoint'
(args.output/'launch-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('exit:',code,'logs:',args.output)
if args.no_xr_runtime:print('expected OpenXR-unavailable checkpoint:',checkpoint)
if text:print(text[-10000:])
raise SystemExit(code if code>=0 else 128-code)
