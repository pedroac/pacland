/* Reads a binary PPM (P6) on stdin, as `grim -t ppm` writes it, and prints the box around the pure red pixels:
 * "LEFT TOP RIGHT BOTTOM", or "none". For tests/magnify.sh, which shows a red window and measures it. */
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int w, h, max;
    if (scanf("P6 %d %d %d", &w, &h, &max) != 3 || w <= 0 || h <= 0 || w > 16384 || h > 16384 || max != 255 || getchar() == EOF) {
        fprintf(stderr, "not a P6 image\n");
        return 2;
    }
    unsigned char *row = malloc((size_t)w * 3);
    if (!row) return 2;
    int left = w, top = h, right = -1, bottom = -1;
    for (int y = 0; y < h; y++) {
        if (fread(row, 3, (size_t)w, stdin) != (size_t)w) { fprintf(stderr, "short image\n"); free(row); return 2; }
        for (int x = 0; x < w; x++)
            if (row[x * 3] > 200 && row[x * 3 + 1] < 60 && row[x * 3 + 2] < 60) {
                if (x < left) left = x;
                if (x > right) right = x;
                if (y < top) top = y;
                bottom = y;
            }
    }
    free(row);
    if (right < 0) puts("none");
    else printf("%d %d %d %d\n", left, top, right, bottom);
    return 0;
}
