# Radar

Sends live spy positions from a Deceive Inc. dedicated server to the spire-scrims caster radar, so casters can follow a match on the map from anywhere. It is read-only: it opens no port, takes no commands and changes nothing in the match.

## Install

**Briefcase:** add this marketplace source in Settings, stop the server, then install **Radar** from **Mods → Available Mods**.

```text
https://github.com/DuarteFaria/deceive-radar/releases/latest/download/catalog.json
```

**By hand:** extract the release zip next to the server's `ue4ss` folder and add `diradar : 1` to `ue4ss/Mods/mods.txt`.

## Set up

1. Sign in to spire-scrims, request a server at `/live/servers`, and copy its config. It starts working once an admin approves it.
2. In Briefcase, open the **Radar** mod's settings and fill in the server key (`dir_…`) and the backend URL (`https://….convex.cloud`) from that page. They're stored in the mod's `Data/config.json`, which Briefcase keeps across updates. The mod picks up a new key within 30 s; restart the server after changing a key that was already working.
3. `Data/radar.log` says when the key is accepted and when a caster is watching.

It sends twice a second while a caster watches, and otherwise only on a map or phase change and every 30 s while people play. Nothing is sent from an empty server.

## How it works

- `Scripts/main.lua` samples every 500 ms on the game thread and appends one frame per line to `Data/radar.jsonl`: each spy's position (at the feet), facing, health, alive, bot and disguise state, name, agent and team, plus the package carrier, map, phase and vault terminals. Spies are read through properties only; calling game functions from there has crashed this server build while it was replicating. Terminals are attached to their spawners, so their world location comes from `K2_GetActorLocation`, once per terminal every 5 s.
- `Scripts/frame.lua` encodes the frame and keeps it within what spire-scrims accepts (16 spies, 16 terminals, names up to 32 characters). Names and terminals are sent when they change and repeated every 10 s.
- `dlls/main.dll`, built from `native/radar.c`, reads the complete lines and posts them with WinHTTP to the Convex `radar:push` mutation. UE4SS loads it, finds no `start_mod`, logs a warning and unloads it; the DLL pins itself first so its thread keeps running. It backs off when the key is refused (10 minutes) or the network fails (up to 60 s).

## Develop

```powershell
pip install lupa
python -m unittest discover -s tests                                 # unit tests; the sender tests need the DLL
python scripts/package.py 0.1.0 --repo DuarteFaria/deceive-radar --install <server folder>
```

Build the DLL from a Visual Studio developer prompt:

```bat
cl /nologo /LD /O2 native\radar.c /Fe:mod\ue4ss\Mods\diradar\dlls\main.dll /link /NOIMPLIB /NOEXP
```

Pushing a `v*` tag runs the tests, builds the DLL and publishes the release.
