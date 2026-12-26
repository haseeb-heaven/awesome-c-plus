# cvi release notes

- Modal editing: **normal**, **insert**, **visual**, **command**
- Motions: `w b e`, `f t ;`, `%`, `gg G`, counts
- Operators: `d c y` + text objects (`iw`, `i"`, `i(`, `ip`, ...)
- Registers, marks, undo/redo, macros, `.` repeat
- Search `/ ? n N`, substitute `:s/pat/repl/g`
- Buffers and window splits

> cvi is written in Modern C+ and ships with 90 end-to-end tests.

```sh
./build.sh && ./bin/cvi samples/tour.cp
```
