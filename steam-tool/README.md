# Playing from Steam

Lets Steam's Play button on macOS start a game's Linux or Android ARM64 version through
Threshold XR. Steam downloads the version, keeps it up to date and checks that you own it.

| In Steam's Compatibility list | Games |
| --- | --- |
| Threshold XR (Linux version) | Half-Life: Alyx |
| Threshold XR (Android version) | SUPERHOT VR, Pistol Whip |

There are two entries because Steam downloads the version that a tool's `from_oslist` names.
Both use the same `run` script, which passes the game's app ID to `threshold-run`.

## Set up

Threshold XR does this for you: choose **Set Up…** beside the game. By hand:

1. Alyx only: install its support libraries with `python3 linux/alyx/fetch_system_libraries.py`.
2. Copy this folder to `~/Library/Application Support/Steam/compatibilitytools.d/threshold-xr`. It uses
   the stack chosen in Threshold XR. To use another runner, add a `config.json` that names it;
   `arguments` apply to every game, `apps` to one:

   ```json
   {"runner": "/path/to/threshold-runtime/bin/threshold-run", "arguments": [], "apps": {"546560": []}}
   ```

3. Restart Steam. In the game's Properties, choose the entry under Compatibility, then press Play.
   Steam downloads that version first if it needs to.

To go back, choose another tool there. Logs are in `~/Library/Logs/ThresholdXR/steam/<app ID>`.

## Android games

The APK stays in Steam's folder. On the first start, and after each update, `threshold-run` unpacks
what the host needs into `~/Library/Application Support/Threshold XR/SteamGames`. Saves are in
`AppData/<package>` beside it, and updates never touch them.

### Saves

Steam only syncs Android saves on a Steam Frame, so `threshold-run` backs them up itself, before and
after each game. It keeps the last 10 different saves in
`~/Library/Application Support/Threshold XR/Backups/Saves`.

```sh
bin/threshold-saves                        # list the backups
bin/threshold-saves restore superhot-vr 2  # go back to number 2; the present save is backed up first
bin/threshold-saves icloud on              # keep them in iCloud Drive too, and play on from another Mac
```

iCloud Drive is off unless you turn it on. If this Mac and iCloud Drive have both changed since they
last matched, a message asks which to use, and the other is kept as a backup.

Pistol Whip only knows Valve's Steam Frame controllers. `android/frame_controller.c` gives it Touch
inputs instead, which Monado maps to PS VR2 Sense controllers.

To add a game, test it, then describe it in `android/steam/<name>.json`: its app ID, Android depot,
title, APK file name, package and saves. Only what `saves` names is backed up. Look through the
game's data folder first: settings files can hold sign-in keys, which belong in `leave_out` if their
names don't already give them away (see `launch/save_backup.py`).
