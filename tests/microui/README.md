# microui tests

```sh
python3 -m unittest tests/microui/test_microui.py -v
```

Builds the app (microui + SDL3 backend compiled from the C+ SDK sources) and
runs `UI_PROOF=1 SDL_VIDEODRIVER=dummy`, checking the `MICROUI frames=` line
and the captured BMP.
