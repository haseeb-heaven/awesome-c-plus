/*******************************************************************************************
*
*   C+ 3D GUI game: first-person maze, built on raylib (the C+ 3D backend).
*
*   Demonstrates:
*     raylib               - real 3D window, Camera3D, DrawCube, DrawPlane
*     stdlib/io.hp         - C+ print() and checked program structure
*     generated SFX        - step/bump/win tones (no asset files)
*
*   The maze layout is original; the 3D rendering follows raylib's official
*   `core_3d_camera_free` example (zlib licence, see examples/apps/THIRD_PARTY.md).
*
*   Build & run (from repo root):
*     sh examples/apps/build.sh maze3d_gui
*     ./examples/apps/out/maze3d_gui
*
*   Deterministic screenshot mode:
*     RAYLIB_PROOF=1 ./examples/apps/out/maze3d_gui
*
********************************************************************************************/

#include "stdlib/io.hp"
#include <raylib.h>
#include <stdlib.h>

#define MAP_W 16
#define MAP_H 16
#define EXIT_X 14
#define EXIT_Y 14

/* Declared directly: Apple's <math.h> union macros trip the C+ checker. */
extern float sinf(float x);
extern float cosf(float x);

/* Local integer-to-text: this app deliberately links only raylib, so it does
 * not pull in the SDL3-based gui_common.hp helpers. */
static void maze_int_text(int value, char *out, int size) {
    char digits[16];
    int count = 0;
    int negative = value < 0;
    unsigned int magnitude = negative ? (unsigned int)(-value)
                                      : (unsigned int)value;
    int i;
    if (out == (char *)0 || size <= 0)
        return;
    if (magnitude == 0u)
        digits[count++] = '0';
    while (magnitude > 0u && count < 15) {
        int digit = '0' + (int)(magnitude % 10u);
        digits[count++] = (char)digit;
        magnitude /= 10u;
    }
    i = 0;
    if (negative && i < size - 1)
        out[i++] = '-';
    while (count > 0 && i < size - 1)
        out[i++] = digits[--count];
    out[i] = '\0';
}

static const char maze[MAP_H][MAP_W + 1] = {
    "1111111111111111",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000110000000001",
    "1000110000000001",
    "1000000000000001",
    "1000000111000001",
    "1000000111000001",
    "1000000111000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1000000000000001",
    "1111111111111111",
};

static float player_x;
static float player_z;
static float angle;
static int steps;
static int won;
static int audio_ready;
static Sound step_sound;
static Sound bump_sound;
static Sound win_sound;

static int cell_is_wall(int x, int y) {
    if (x < 0 || x >= MAP_W || y < 0 || y >= MAP_H)
        return 1;
    return maze[y][x] == '1';
}

static Sound make_tone(float seconds, float frequency) {
    unsigned int rate = 44100;
    unsigned int frames = (unsigned int)(seconds * (float)rate);
    short *samples = (short *)MemAlloc(frames * sizeof(short));
    Wave wave;
    Sound sound;
    unsigned int i;
    for (i = 0; i < frames; i++) {
        float t = (float)i / (float)rate;
        float envelope = 1.0f - ((float)i / (float)frames);
        float value = sinf(2.0f * PI * frequency * t) * envelope * 0.30f;
        samples[i] = (short)(value * 32767.0f);
    }
    wave.frameCount = frames;
    wave.sampleRate = rate;
    wave.sampleSize = 16;
    wave.channels = 1;
    wave.data = samples;
    sound = LoadSoundFromWave(wave);
    UnloadWave(wave);
    return sound;
}

static void init_audio(void) {
    InitAudioDevice();
    if (IsAudioDeviceReady()) {
        step_sound = make_tone(0.04f, 620.0f);
        bump_sound = make_tone(0.10f, 120.0f);
        win_sound = make_tone(0.30f, 1040.0f);
        audio_ready = 1;
    }
}

static void reset_game(void) {
    player_x = 2.5f;
    player_z = 2.5f;
    angle = 0.0f;
    steps = 0;
    won = 0;
}

static int try_move(float dx, float dz) {
    float nx = player_x + dx;
    float nz = player_z + dz;
    if (cell_is_wall((int)nx, (int)player_z))
        nx = player_x;
    if (cell_is_wall((int)player_x, (int)nz))
        nz = player_z;
    if (nx == player_x && nz == player_z)
        return 0;
    player_x = nx;
    player_z = nz;
    steps++;
    if ((int)player_x == EXIT_X && (int)player_z == EXIT_Y)
        won = 1;
    return 1;
}

static void draw_world(void) {
    int x;
    int y;
    Camera3D camera = {0};
    char hud[64];

    camera.position.x = player_x;
    camera.position.y = 0.55f;
    camera.position.z = player_z;
    camera.target.x = player_x + cosf(angle);
    camera.target.y = 0.55f;
    camera.target.z = player_z + sinf(angle);
    camera.up.x = 0.0f;
    camera.up.y = 1.0f;
    camera.up.z = 0.0f;
    camera.fovy = 70.0f;
    camera.projection = CAMERA_PERSPECTIVE;

    BeginDrawing();
    ClearBackground((Color){10, 12, 20, 255});
    BeginMode3D(camera);
    DrawPlane((Vector3){8.0f, 0.0f, 8.0f}, (Vector2){16.0f, 16.0f},
              (Color){34, 36, 44, 255});
    for (y = 0; y < MAP_H; y++) {
        for (x = 0; x < MAP_W; x++) {
            if (maze[y][x] != '1')
                continue;
            {
                Color wall = (Color){70, 96, 150, 255};
                if ((x + y) % 2 == 0)
                    wall = (Color){58, 82, 132, 255};
                DrawCube((Vector3){(float)x + 0.5f, 0.5f, (float)y + 0.5f},
                         1.0f, 1.0f, 1.0f, wall);
                DrawCubeWires((Vector3){(float)x + 0.5f, 0.5f,
                                        (float)y + 0.5f},
                              1.0f, 1.0f, 1.0f, (Color){110, 150, 220, 255});
            }
        }
    }
    DrawCube((Vector3){(float)EXIT_X + 0.5f, 0.5f, (float)EXIT_Y + 0.5f},
             0.9f, 0.9f, 0.9f, (Color){80, 230, 140, 255});
    DrawCubeWires((Vector3){(float)EXIT_X + 0.5f, 0.5f, (float)EXIT_Y + 0.5f},
                  0.95f, 0.95f, 0.95f, (Color){190, 255, 210, 255});
    EndMode3D();

    DrawRectangle(0, 0, GetScreenWidth(), 44, (Color){18, 24, 40, 255});
    DrawText("C+ MAZE 3D - raylib", 14, 12, 20, (Color){120, 220, 255, 255});
    maze_int_text(steps, hud, (int)sizeof(hud));
    DrawText(TextFormat("STEPS %s", hud), 300, 14, 20,
             (Color){120, 225, 160, 255});
    DrawText("Find the green exit cube", 14, 30, 16,
             (Color){190, 200, 220, 255});
    DrawCircle(GetScreenWidth() / 2, GetScreenHeight() / 2, 3,
               (Color){255, 230, 120, 255});

    if (won) {
        DrawRectangle(GetScreenWidth() / 2 - 150,
                      GetScreenHeight() / 2 - 40, 300, 80,
                      (Color){16, 40, 26, 255});
        DrawText("EXIT REACHED!", GetScreenWidth() / 2 - 90,
                 GetScreenHeight() / 2 - 18, 24,
                 (Color){120, 250, 160, 255});
        DrawText("Press R to restart", GetScreenWidth() / 2 - 80,
                 GetScreenHeight() / 2 + 8, 16,
                 (Color){210, 230, 220, 255});
    }
    DrawText("WASD move  arrows turn  R restart  Esc quit", 14,
             GetScreenHeight() - 24, 16, (Color){130, 140, 160, 255});
    EndDrawing();
}

int main(void) {
    const int proof = getenv("RAYLIB_PROOF") != (char *)0;
    int frames = 0;

    InitWindow(900, 600, "C+ Maze 3D - raylib");
    SetTargetFPS(60);
    reset_game();
    init_audio();

    while (!WindowShouldClose()) {
        int moved = 0;
        if (proof) {
            /* Walk the perimeter: east along the top row, then south. */
            if (player_x < 14.4f && angle > -0.05f && angle < 0.05f) {
                moved = try_move(0.14f, 0.0f);
            } else if (player_z < 14.4f) {
                if (angle < 1.55f)
                    angle += 0.08f;
                else
                    moved = try_move(0.0f, 0.14f);
            }
        } else {
            float dx = 0.0f;
            float dz = 0.0f;
            if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP)) {
                dx = cosf(angle) * 0.08f;
                dz = sinf(angle) * 0.08f;
            }
            if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN)) {
                dx = -cosf(angle) * 0.08f;
                dz = -sinf(angle) * 0.08f;
            }
            if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT))
                angle -= 0.045f;
            if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT))
                angle += 0.045f;
            if (dx != 0.0f || dz != 0.0f)
                moved = try_move(dx, dz);
            if (IsKeyPressed(KEY_R))
                reset_game();
        }

        if (audio_ready) {
            if (moved)
                PlaySound(step_sound);
            if (won && frames % 40 == 0)
                PlaySound(win_sound);
        }
        draw_world();
        frames++;
        if (proof && frames == 120)
            TakeScreenshot("examples/apps/out/maze3d_gui.png");
        if (proof && frames >= 420) {
            break;
        }
    }

    print("MAZE3D_GUI frames=", frames, " steps=", steps, " won=", won);
    if (audio_ready) {
        UnloadSound(step_sound);
        UnloadSound(bump_sound);
        UnloadSound(win_sound);
    }
    if (IsAudioDeviceReady())
        CloseAudioDevice();
    CloseWindow();
    return frames >= 1 ? 0 : 1;
}
