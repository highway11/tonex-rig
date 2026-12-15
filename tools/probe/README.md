# Pedal probe

PC-side tests against the real pedal. Close OpenRig first: only one program can use the pedal.

```
.venv\Scripts\python.exe probe.py info        version, installed or RAM, presets   (reads only)
.venv\Scripts\python.exe probe.py backup      all presets and captures to backups/ (reads only)
.venv\Scripts\python.exe probe.py roundtrip   write an empty slot, read back, compare
.venv\Scripts\python.exe probe.py stress      load 30 songs into slots 6-15, count dropouts
.venv\Scripts\python.exe play.py              listening test, played from the PC keyboard
.venv\Scripts\python.exe autoplay.py          the same actions automatically, with dropout counts
.venv\Scripts\python.exe -m pytest -q         codec and safety-gate tests (no pedal needed)
```

`codec.check_allowed` refuses every command that writes flash or touches firmware, and every
write to a slot that may be sounding. All sends go through it.

Setup: `py -3.12 -m venv .venv`, then `.venv\Scripts\pip install -r requirements.txt`.

After testing, power-cycle the pedal before opening OpenRig, so it doesn't see test presets.
