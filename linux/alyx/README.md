# Half-Life: Alyx

Runs the ARM64 Linux version of Half-Life: Alyx that Steam installs. Nothing in the
Steam folder is changed permanently: files a run replaces are put back when it ends.

| File | Purpose |
| --- | --- |
| `kl_renderer_find.*` | Finds the four particle-query functions in Valve's renderer |
| `kl_query_compat.*`, `kl_query_lifecycle.*` | Replaces them with versions that suit Metal |
| `steam.json` | Where the game keeps its libraries, and which files a run replaces |
| `system-libraries.json`, `fetch_system_libraries.py` | Pinned Debian libraries the game expects from Linux |
| `vr_fidelity_levels_override.csv` | Render scales used by the profile's fidelity setting |
| `steam-tool/` | Compatibility tool that starts the game from Steam's Play button |

## Set up

1. Install the support libraries: `python3 linux/alyx/fetch_system_libraries.py`
2. Copy `steam-tool` to `~/Library/Application Support/Steam/compatibilitytools.d/txr-alyx-native`
   and add a `config.json` naming the runner:

   ```json
   {"runner": "/path/to/threshold-runtime/bin/threshold-run", "arguments": []}
   ```

3. Restart Steam. In the game's Properties, choose "Half-Life: Alyx (native)" under
   Compatibility, then press Play. Steam downloads the Linux program files (about
   190 MB if the Windows version is installed), and Play starts the game after that.
   The first start is slow for about 25 seconds while macOS compiles shaders.

To go back, choose another tool there. To run it without Steam's Play button (Steam must
still be open): `bin/threshold-run alyx --steam-install "<Steam library>/steamapps/common/Half-Life Alyx"`.

## Game updates

The host looks for the four functions by content. Each is hashed whole, leaving out only
the parts that say where other code and data are, and must occur exactly once. An update
that moves them needs no change here. If Valve changes one of them, the launcher says the
release is not supported and nothing is patched. To check a file by hand:

```sh
alyx_host --check-renderer "<game>/game/bin/linuxsteamrtarm64/librendersystemvulkan.so"
```

If it reports a change, compare the functions in a disassembler with a supported release.
`kl_query_compat.c` depends on the query ring's layout and on the query API's method slots,
so confirm both still hold before adding a signature to `kl_renderer_find.c`.
