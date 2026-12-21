// Freestanding x64 application. One self-contained text section, no CRT.
typedef unsigned long long U64;
typedef U64 (*Gate)(U64, U64, U64);
#define ABS(x) ((x) < 0 ? -(x) : (x))

void Dusk(Gate call, volatile unsigned *screen)
{
    unsigned time = 0, night = 0;
    for (;;) {
        for (int y = 0; y < 270; ++y) {
            int water = y >= 169, depth = y - 168;
            unsigned r = (y * 733u + time * 3u) >> 3;
            r = (r ^ (r >> 7)) * 2654435761u;
            int shift = water ? ((int)(r >> 25) - 64) * (depth + 12) / 390 : 0;
            int v = water ? 168 - depth * 2 / 3 : y;
            unsigned sky;
            // Violet to warm coral haze
            if (v < 96)
                sky = 0x0b1030u + v * 0x010001u + (v / 3) * 256u;
            else
                sky = 0x6b3090u + (v - 96) * 0x020100u;
            for (int x = 0; x < 480; ++x) {
                int u = x - 240 + shift, h = v - 123, d = u * u + h * h;
                unsigned color = sky;
                if (d < 11000) {
                    unsigned glow = (11000 - d) / 160;
                    unsigned red = (color >> 16) + glow;
                    color = ((red > 255 ? 255 : red) << 16) | (color & 65535);
                }
                if (d < 3364 && (v < 111 || v % 10 > 1 + (v - 110) / 22))
                    color = 0xffef9au - (v - 65) * 0x000201u;
                int a = ABS(u + 65), b = ABS(u - 92);
                int ridge = ABS(u) / 4 + ABS((a % 76) - 38) / 2 + ABS((b % 43) - 21) / 3;
                if (v > 168 - ridge)
                    color = 0x563962;
                if (v > 176 - ABS(u) / 4 - ABS((b % 63) - 31) / 2)
                    color = 0x281d48;
                if (v > 180 - ABS(u) / 5 - ABS((a % 48) - 24) / 3)
                    color = 0x100f2b;
                if (water) {
                    color = ((color & 0xfefefe) >> 1) + 0x030827;
                    if (ABS(u) < (int)(r % 36) + depth / 3 && (r & 3) == 1)
                        color = 0xffac72u - depth * 0x010100u;
                    if (depth % 9 == 0 && ((r + x) % 91) < 21)
                        color = 0x765887;
                }
                if (night)
                    color = ((color & 0xfefefe) >> 1) + 0x002170;
                screen[y * 480 + x] = color;
            }
        }
        unsigned seed = 157u;
        for (int i = 0; i < 165; ++i) {
            seed = seed * 1664525u + 1013904223u;
            unsigned x = 1 + (seed >> 9) % 478, y = 1 + seed % 83, p = y * 480 + x;
            if (y > 54 && x > 188 && x < 292)
                continue;
            unsigned light = (time + i * 17) & 63;
            screen[p] = 0x9695bfu + light * 0x010101;
            if (light > 56 && i % 6 == 0)
                screen[p + 1] = screen[p - 1] = screen[p - 480] = screen[p + 480] = 0xadaacd;
        }
        for (int j = 0; j < 3; ++j) {
            int x = (int)((time * (3 + j) + j * 173) % 840) - 190;
            for (int k = 0; k < 50; k++) {
                int px = x - k, py = 12 + j * 10 + (px + 40) / 6;
                if (px >= 0 && px < 480 && py < 88)
                    screen[py * 480 + px] = 0xfff7ffu - k * 0x040403u;
            }
        }
        U64 key = call(6, time, night);
        if (key == 1) {
            call(5, 0, 0);
            return;
        }
        if (key == 57)
            night ^= 1;
        ++time;
    }
}
