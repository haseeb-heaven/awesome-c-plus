# nuklear-gui tests

```sh
python3 -m unittest tests/nuklear-gui/test_nuklear_gui.py -v
```

Builds the app (Nuklear + SDL3 objects compiled from the C+ SDK sources) and
runs `GUI_PROOF=1 SDL_VIDEODRIVER=dummy`, checking the `NUKLEAR_GUI frames=`
proof line and the captured BMP frame.
