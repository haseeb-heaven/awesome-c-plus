/*
 * game_keys.h — key bitmask shared by the WASM game wrappers and web/game.js.
 * `held` carries keys currently down, `pressed` carries keys that went down
 * since the previous frame (edge-triggered actions).
 */
#ifndef CP_GAME_KEYS_H
#define CP_GAME_KEYS_H

#define CPK_UP     (1u << 0)
#define CPK_DOWN   (1u << 1)
#define CPK_LEFT   (1u << 2)
#define CPK_RIGHT  (1u << 3)
#define CPK_W      (1u << 4)
#define CPK_A      (1u << 5)
#define CPK_S      (1u << 6)
#define CPK_D      (1u << 7)
#define CPK_SPACE  (1u << 8)
#define CPK_SHIFT  (1u << 9)
#define CPK_Q      (1u << 10)
#define CPK_E      (1u << 11)
#define CPK_R      (1u << 12)
#define CPK_G      (1u << 13)
#define CPK_X      (1u << 14)
#define CPK_1      (1u << 15)
#define CPK_2      (1u << 16)
#define CPK_3      (1u << 17)
#define CPK_4      (1u << 18)
#define CPK_PLUS   (1u << 19)
#define CPK_MINUS  (1u << 20)
#define CPK_P      (1u << 21)
#define CPK_M      (1u << 22)
#define CPK_ENTER  (1u << 23)
#define CPK_CTRL   (1u << 24)
#define CPK_ESC    (1u << 25)
#define CPK_TAB    (1u << 26)
#define CPK_Y      (1u << 27)
#define CPK_N      (1u << 28)
#define CPK_5      (1u << 29)
#define CPK_C      (1u << 30)
#define CPK_F      (1u << 31)
#endif
