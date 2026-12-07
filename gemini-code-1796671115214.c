#include <tice.h>
#include <graphx.h>
#include <keypadc.h>
#include <math.h>

#define SCREEN_W    320
#define SCREEN_H    240
#define TILE_SHIFT  4           // 16px tiles
#define TILE_SIZE   (1 << TILE_SHIFT)
#define MAP_W       20
#define MAP_H       15

// 90 rays (every 4 degrees) gives crisp wall corners and smooth shadows
#define NUM_RAYS    90
#define MAX_DIST_PX 130

// 8.8 Fixed-Point using 32-bit ints (no 24-bit overflow, no slow 64-bit math)
typedef int32_t fixed8_t;
#define FP_SHIFT    8
#define FP_ONE      (1 << FP_SHIFT)

// Colors
#define COL_DARK    0x00
#define COL_LIGHT   0x4A
#define COL_WALL    0x18
#define COL_PLAYER  0xE7

static const uint8_t worldMap[MAP_H][MAP_W] = {
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
    {1,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,1,1,0,0,0,0,0,0,0,0,1,1,1,0,0,0,1},
    {1,0,0,1,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,1,1,0,0,0,1,1,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,1,0,0,0,0,0,1,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,1,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,1},
    {1,0,0,1,1,0,0,0,0,1,0,0,0,1,1,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1}
};

static fixed8_t cosTable[NUM_RAYS];
static fixed8_t sinTable[NUM_RAYS];
static uint32_t deltaXTable[NUM_RAYS];
static uint32_t deltaYTable[NUM_RAYS];

void initTables(void) {
    for (int i = 0; i < NUM_RAYS; i++) {
        float angle = (2.0f * 3.14159265f * i) / NUM_RAYS;
        float c = cosf(angle);
        float s = sinf(angle);

        cosTable[i] = (fixed8_t)(c * FP_ONE);
        sinTable[i] = (fixed8_t)(s * FP_ONE);

        float absC = fabsf(c);
        float absS = fabsf(s);
        deltaXTable[i] = (absC < 0.005f) ? 65535 : (uint32_t)((1.0f / absC) * FP_ONE);
        deltaYTable[i] = (absS < 0.005f) ? 65535 : (uint32_t)((1.0f / absS) * FP_ONE);
    }
}

static inline void castRayFast(int startPxX, int startPxY, uint8_t rayIdx, int *hitX, int *hitY) {
    int mapX = startPxX >> TILE_SHIFT;
    int mapY = startPxY >> TILE_SHIFT;

    int subX = startPxX & (TILE_SIZE - 1);
    int subY = startPxY & (TILE_SIZE - 1);

    fixed8_t dirX = cosTable[rayIdx];
    fixed8_t dirY = sinTable[rayIdx];
    uint32_t deltaDistX = deltaXTable[rayIdx];
    uint32_t deltaDistY = deltaYTable[rayIdx];

    uint32_t sideDistX, sideDistY;
    int stepX, stepY;

    if (dirX < 0) {
        stepX = -1;
        sideDistX = ((uint32_t)subX * deltaDistX) >> TILE_SHIFT;
    } else {
        stepX = 1;
        sideDistX = ((uint32_t)(TILE_SIZE - subX) * deltaDistX) >> TILE_SHIFT;
    }

    if (dirY < 0) {
        stepY = -1;
        sideDistY = ((uint32_t)subY * deltaDistY) >> TILE_SHIFT;
    } else {
        stepY = 1;
        sideDistY = ((uint32_t)(TILE_SIZE - subY) * deltaDistY) >> TILE_SHIFT;
    }

    const uint32_t maxTileDist = ((uint32_t)MAX_DIST_PX << FP_SHIFT) >> TILE_SHIFT;
    uint32_t dist = 0;

    while (dist < maxTileDist) {
        if (sideDistX < sideDistY) {
            dist = sideDistX;
            sideDistX += deltaDistX;
            mapX += stepX;
        } else {
            dist = sideDistY;
            sideDistY += deltaDistY;
            mapY += stepY;
        }

        if ((unsigned)mapX >= MAP_W || (unsigned)mapY >= MAP_H) break;
        if (worldMap[mapY][mapX]) break;
    }

    if (dist > maxTileDist) dist = maxTileDist;

    // 32-bit multiply prevents overflow; >> 4 converts tile distance (8.8 FP) * dir (8.8 FP) to pixels
    int hx = startPxX + (int)(((int32_t)dist * dirX) >> (FP_SHIFT + FP_SHIFT - TILE_SHIFT));
    int hy = startPxY + (int)(((int32_t)dist * dirY) >> (FP_SHIFT + FP_SHIFT - TILE_SHIFT));

    if (hx < 0) hx = 0;
    else if (hx >= SCREEN_W) hx = SCREEN_W - 1;
    if (hy < 0) hy = 0;
    else if (hy >= SCREEN_H) hy = SCREEN_H - 1;

    *hitX = hx;
    *hitY = hy;
}

bool canMoveTo(int x, int y, int radius) {
    int left   = (x - radius) >> TILE_SHIFT;
    int right  = (x + radius) >> TILE_SHIFT;
    int top    = (y - radius) >> TILE_SHIFT;
    int bottom = (y + radius) >> TILE_SHIFT;

    for (int r = top; r <= bottom; r++) {
        for (int c = left; c <= right; c++) {
            if ((unsigned)r >= MAP_H || (unsigned)c >= MAP_W) return false;
            if (worldMap[r][c]) return false;
        }
    }
    return true;
}

int main(void) {
    initTables();

    int playerX = 160;
    int playerY = 120;
    const int speed  = 3;
    const int radius = 4;

    int rayEndX[NUM_RAYS];
    int rayEndY[NUM_RAYS];

    gfx_Begin();
    gfx_SetDrawBuffer();

    while (true) {
        kb_Scan();
        if (kb_Data[6] & kb_Clear) break;

        int nextX = playerX;
        int nextY = playerY;
        if (kb_Data[7] & kb_Left)  nextX -= speed;
        if (kb_Data[7] & kb_Right) nextX += speed;
        if (canMoveTo(nextX, playerY, radius)) playerX = nextX;

        if (kb_Data[7] & kb_Up)    nextY -= speed;
        if (kb_Data[7] & kb_Down)  nextY += speed;
        if (canMoveTo(playerX, nextY, radius)) playerY = nextY;

        for (uint8_t i = 0; i < NUM_RAYS; i++) {
            castRayFast(playerX, playerY, i, &rayEndX[i], &rayEndY[i]);
        }

        // 1. Clear background to black shadow
        gfx_FillScreen(COL_DARK);

        // 2. Draw every adjacent ray slice cleanly (no skipped corners)
        gfx_SetColor(COL_LIGHT);
        for (uint8_t i = 0; i < NUM_RAYS - 1; i++) {
            gfx_FillTriangle_NoClip(playerX, playerY, rayEndX[i], rayEndY[i], rayEndX[i + 1], rayEndY[i + 1]);
        }
        gfx_FillTriangle_NoClip(playerX, playerY, rayEndX[NUM_RAYS - 1], rayEndY[NUM_RAYS - 1], rayEndX[0], rayEndY[0]);

        // 3. Draw walls
        gfx_SetColor(COL_WALL);
        for (uint8_t r = 0; r < MAP_H; r++) {
            int drawY = r << TILE_SHIFT;
            for (uint8_t c = 0; c < MAP_W; c++) {
                if (worldMap[r][c]) {
                    gfx_FillRectangle_NoClip(c << TILE_SHIFT, drawY, TILE_SIZE, TILE_SIZE);
                }
            }
        }

        // 4. Draw player
        gfx_SetColor(COL_PLAYER);
        gfx_FillCircle_NoClip(playerX, playerY, radius);

        gfx_SwapDraw();
    }

    gfx_End();
    return 0;
}