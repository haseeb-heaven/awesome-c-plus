# caudacity benchmark results

Machine: macOS arm64, measured with `caudacity --bench --seconds 30` (1323000 frames, 2 ch, 44100 Hz).

## Built-in DSP & codec benchmark (C+, release build)

| Operation | Time (ms) | Throughput (xRT) | Bandwidth (MB/s) |
| --- | ---: | ---: | ---: |
| gain +3 dB | 1.13 | 26643.0 | 8964.2 |
| normalize -1 dB | 5.62 | 5338.1 | 1796.0 |
| reverse | 2.36 | 12733.4 | 4284.2 |
| fade in 10% | 0.34 | 89285.7 | 30040.7 |
| eq peaking +3 dB | 78.64 | 381.5 | 128.3 |
| lowpass 4 kHz | 96.78 | 310.0 | 104.3 |
| stereo->mono | 16.76 | 1789.9 | 602.2 |
| wav16 encode | 21.20 | 1414.8 | 476.0 |
| wav16 decode | 5.48 | 5470.5 | 1840.6 |
| wav32f encode | 149.92 | 200.1 | 67.3 |
| wav32f decode | 4.78 | 6274.8 | 2111.2 |

## Baseline comparison (same 30 s stereo 44.1 kHz material)

| Baseline | Measurement | Equivalent throughput |
| --- | ---: | ---: |
| Python `wave` + `array.frombytes` decode | 1.8 ms | 17128.6 xRT |
| Python pure loop +3 dB gain | 2585.9 ms | 11.6 xRT |
| ffmpeg process: +3 dB gain, 16-bit WAV in/out | 281.6 ms | 106.5 xRT |

C+ gain is 2288x faster than the Python sample loop. Python's read + gain path takes 2588 ms in total, 0.8 ms of which is a raw byte read with no float conversion.

C+ in-process WAV16 decode + gain (+3 dB) + WAV16 encode takes 26.7 ms (1124 xRT); ffmpeg's end-to-end process doing the same job takes 282 ms (107 xRT) including start-up and file I/O.

Note: Python's raw WAV read (1.75 ms) is faster than C+'s WAV16 decode (5.48 ms) because Python returns a byte string without converting to float samples, while caudacity allocates and converts every sample to float32.

Input WAV: 5.05 MB, 1323000 frames at 44100 Hz.

Notes: xRT = audio seconds processed per wall-clock second. C+ decode rows read the whole file into memory with `cau_read_file` + `audio_parse_wav`; encode rows write to `/tmp`. Baselines are measured in Python 3 on the same machine in the same run. ffmpeg timings include process start-up and file I/O.
