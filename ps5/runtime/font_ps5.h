/* GDI text on the console with stb_truetype (in place of FreeType + fontconfig). Included by runtime/win32/gdi32.c.
 * The font files are the ones the game names (Comic Sans MS, Arial, Times New Roman, Courier New), from /app0/fonts. */
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

typedef struct FontFile { uint8_t *data; stbtt_fontinfo info; } FontFile;

static FontFile *font_file(const char *name)
{
    static struct { char name[32]; FontFile *f; } cache[16];
    static int n;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&lock);
    for (int k = 0; k < n; k++) if (!strcmp(cache[k].name, name)) { FontFile *f = cache[k].f; pthread_mutex_unlock(&lock); return f; }
    char path[256]; snprintf(path, sizeof path, "/app0/fonts/%s", name);
    FontFile *font = NULL;
    FILE *in = fopen(path, "rb");
    if (in) {
        fseek(in, 0, SEEK_END); long size = ftell(in); fseek(in, 0, SEEK_SET);
        font = calloc(1, sizeof *font); font->data = size > 0 ? malloc((size_t)size) : NULL;
        if (!font->data || fread(font->data, 1, (size_t)size, in) != (size_t)size ||
            !stbtt_InitFont(&font->info, font->data, stbtt_GetFontOffsetForIndex(font->data, 0))) { free(font->data); free(font); font = NULL; }
        fclose(in);
    }
    if (!font) fprintf(stderr, "[font] cannot load %s\n", path);
    if (n < 16) { snprintf(cache[n].name, sizeof cache[n].name, "%s", name); cache[n++].f = font; }
    pthread_mutex_unlock(&lock);
    return font;
}

static FontFile *pick_font(const char *face, int weight)
{
    const char *stem = !strncasecmp(face, "comic", 5) ? "comic" : !strncasecmp(face, "times", 5) ? "times" :
                       !strncasecmp(face, "courier", 7) || !strcasecmp(face, "fixedsys") || !strcasecmp(face, "terminal") ? "cour" : "arial";
    char name[32];
    snprintf(name, sizeof name, "%s%s.ttf", stem, weight >= 600 ? "bd" : "");
    FontFile *f = font_file(name);
    if (!f) { snprintf(name, sizeof name, "%s.ttf", stem); f = font_file(name); }
    return f ? f : font_file("arial.ttf");
}

static uint32_t make_font(int height, int weight, int italic, const char *face)
{
    GObj *o = calloc(1, sizeof *o); if (!o) return 0;
    o->type = G_FONT; o->height = height; o->weight = weight; o->italic = italic;
    snprintf(o->face, sizeof o->face, "%s", face);
    o->font = pick_font(face, weight);
    if (!o->font) { free(o); return 0; }
    int asc, desc, gap; stbtt_GetFontVMetrics(&o->font->info, &asc, &desc, &gap);
    const float em = stbtt_ScaleForMappingEmToPixels(&o->font->info, 1.0f);       /* pixels per unit at em = 1 */
    /* Windows: a negative height is the em height, a positive one the cell (ascent + descent) */
    float size = height < 0 ? (float)-height : height > 0 ? height / (em * (float)(asc - desc)) : 12.0f;
    if (size < 1) size = 1;
    o->scale = em * size;
    o->ascent = (int)ceilf(asc * o->scale); o->descent = (int)ceilf(-desc * o->scale);
    o->internal_leading = o->ascent + o->descent - (int)lroundf(size); if (o->internal_leading < 0) o->internal_leading = 0;
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&o->font->info, 'x', &adv, &lsb); o->avg_w = (int)lroundf(adv * o->scale);
    stbtt_GetCodepointHMetrics(&o->font->info, 'W', &adv, &lsb); o->max_w = (int)lroundf(adv * o->scale);
    return g_new(o);
}

static double advance(GObj *f, uint16_t ch)
{
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&f->font->info, ch, &adv, &lsb);
    return (double)(adv * f->scale);
}

static void draw_text(GObj *d, int x, int y, const uint16_t *s, int n)
{
    GObj *bm = G(d->bitmap, G_BITMAP), *f = dc_font(d); if (!bm || !f || n <= 0) return;
    const uint32_t tc = d->text_color, bc = d->bk_color;
    const uint32_t fg = ((tc & 255) << 16) | (tc & 0xff00) | ((tc >> 16) & 255), bg = ((bc & 255) << 16) | (bc & 0xff00) | ((bc >> 16) & 255);
    double width = 0; for (int i = 0; i < n; ++i) width += advance(f, s[i]);
    if (d->bk_mode == 2) for (int yy = y; yy < y + f->ascent + f->descent; ++yy)
        for (int xx = x; xx < x + (int)ceil(width); ++xx) if (xx >= 0 && xx < bm->bw && yy >= 0 && yy < bm->bh) bm->px[yy * bm->bw + xx] = bg;
    double pen = x;
    for (int i = 0; i < n; ++i) {
        int w, h, xoff, yoff;
        unsigned char *g = stbtt_GetCodepointBitmap(&f->font->info, f->scale, f->scale, s[i], &w, &h, &xoff, &yoff);
        for (int row = 0; g && row < h; ++row) for (int col = 0; col < w; ++col) {
            const int xx = (int)lround(pen) + xoff + col, yy = y + f->ascent + yoff + row;
            if (xx < 0 || xx >= bm->bw || yy < 0 || yy >= bm->bh) continue;
            const unsigned a = g[row * w + col];
            const uint32_t old = bm->px[yy * bm->bw + xx];
            uint32_t color = 0;
            for (int shift = 0; shift < 24; shift += 8)
                color |= ((((fg >> shift) & 255) * a + ((old >> shift) & 255) * (255 - a)) / 255) << shift;
            bm->px[yy * bm->bw + xx] = color;
        }
        if (g) stbtt_FreeBitmap(g, NULL);
        pen += advance(f, s[i]);
    }
}
