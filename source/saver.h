/* The screensaver, for tube TVs that can burn in: a black screen with either bars that follow the sound
   or music notes that float upward and pulse with it. The notes keep moving and the bars keep changing
   height and color.
   Included once by main.c, after the drawing helpers. */
#define VN 1024                    /* samples looked at each frame, about 21 ms of sound */
#define VBARS 32
#define BAR_W 12
#define BAR_GAP 5
#define FLOOR 320                  /* where the bars stand */
#define BAR_MAX 140                /* the tallest bar, in pixels */
#define SPARKS 80
#define NOTES 10

typedef struct { float x, y, size, speed, sway; int kind, color; } Note;
static Note notes[NOTES];
static float bar_h[VBARS];         /* 0 to 1 */
static float peak[VBARS], peak_fall[VBARS];   /* the cap over each bar, and how fast it is dropping */
typedef struct { float x, y, speed, drift, life; int bar; } Spark;
static Spark sparks[SPARKS];
static float spark_wait;           /* a short rest between bursts */
static bool beat_hit;
static float pulse, bass_avg;      /* how hard the notes are pulsing, and the usual bass level */
static float saver_t;              /* seconds since the screensaver started */
static float saver_a;              /* how solid the screensaver is while it fades in over the app, 0 to 1 */
static u32 faded(u32 c) { return (c & 0xFFFFFF00u) | (u32)((c & 255) * saver_a); }

/* A fast Fourier transform: turns the samples into how strong each pitch is. */
static void fft(float *re, float *im)
{
    for (int i = 1, j = 0; i < VN; i++) {
        int bit = VN >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { float a = re[i]; re[i] = re[j]; re[j] = a; a = im[i]; im[i] = im[j]; im[j] = a; }
    }
    for (int len = 2; len <= VN; len <<= 1) {
        float a = -2 * 3.14159265f / len, wr = cosf(a), wi = sinf(a);
        for (int i = 0; i < VN; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int u = i + k, v = u + len / 2;
                float tr = re[v] * cr - im[v] * ci, ti = re[v] * ci + im[v] * cr;
                re[v] = re[u] - tr; im[v] = im[u] - ti; re[u] += tr; im[u] += ti;
                float n = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = n;
            }
        }
    }
}

/* Reads the sound being played and updates the bar heights and the pulse. dt is the frame time in seconds. */
static void saver_listen(float dt)
{
    static s16 pcm[VN]; static float re[VN], im[VN];
    audio_snapshot(pcm, VN);
    for (int i = 0; i < VN; i++) {
        float window = 0.5f - 0.5f * cosf(2 * 3.14159265f * i / (VN - 1));
        re[i] = pcm[i] / 32768.0f * window; im[i] = 0;
    }
    fft(re, im);
    float bass = 0;
    for (int b = 0, lo = 1, hi; b < VBARS; b++, lo = hi) {   /* each bar covers a wider range of pitches than the one before */
        hi = (int)(powf(256.0f, (b + 1) / (float)VBARS) + 0.5f);
        if (hi <= lo) hi = lo + 1;                     /* the low bars get one pitch step each, so no two are the same */
        float top = 0;
        for (int k = lo; k < hi; k++) { float m = sqrtf(re[k] * re[k] + im[k] * im[k]) * 4 / VN; if (m > top) top = m; }
        if (lo < 6 && top > bass) bass = top;
        float v = (20 * log10f(top + 1e-6f) + 54 + b * 0.65f) / 50;     /* high pitches are quieter, so they get a lift */
        v = v < 0 ? 0 : v > 1 ? 1 : v;
        if (v > bar_h[b]) bar_h[b] += (v - bar_h[b]) * 0.6f;
        else { bar_h[b] -= 1.8f * dt; if (bar_h[b] < v) bar_h[b] = v; }
    }
    float beat = bass_avg > 0.01f ? (bass - bass_avg) / bass_avg : 0;   /* a jump above the usual bass is a beat */
    beat = beat < 0 ? 0 : beat > 1 ? 1 : beat;
    bass_avg += (bass - bass_avg) * (dt < 1 ? dt : 1);
    beat_hit = beat > 0.35f;
    float loud = bass * 2.5f; if (loud > 1) loud = 1;
    float want = 0.35f * loud + 0.65f * beat;
    if (want > pulse) pulse += (want - pulse) * 0.6f;
    else pulse += (want - pulse) * (dt * 7 < 1 ? dt * 7 : 1);
}

static float rnd(float lo, float hi) { return lo + (hi - lo) * (rand() % 10000) / 10000.0f; }
/* Puts a note in one of NOTES columns, so they stay spread across the screen. */
static void note_new(int i, float y)
{
    Note *n = &notes[i];
    float col = (W - 80) / NOTES;
    n->x = 40 + col * (i + rnd(0.2f, 0.8f)); n->y = y;
    n->size = rnd(30, 54); n->speed = rnd(18, 40); n->sway = rnd(0, 6.28f);
    n->kind = rand() % 3; n->color = rand() % 3;
}
static void saver_start(void)
{
    if (!IC[I_NOTE]) { IC[I_NOTE] = ld(ph_music_note_png); IC[I_NOTE2] = ld(ph_music_notes_png); IC[I_NOTE3] = ld(ph_music_note_simple_png); }
    saver_t = 0; pulse = 0; bass_avg = 0;
    memset(bar_h, 0, sizeof bar_h);
    memset(peak, 0, sizeof peak); memset(peak_fall, 0, sizeof peak_fall);
    memset(sparks, 0, sizeof sparks); spark_wait = 0;
    srand((unsigned)time(NULL));
    for (int i = 0; i < NOTES; i++) note_new(i, 40 + ((i * 3) % NOTES) * 44);
}

/* The song and the band, or the station's name when it sends no song line. */
static void saver_names(void)
{
    if (!have_now) return;
    RadioInfo ri; radio_info(&ri);
    if (ri.state == R_IDLE || ri.state == R_FAILED) return;     /* nothing from a station is being heard */
    char f[400], band_name[256] = ""; const char *song = now.name;
    float room = W - 120, x = W / 2 - OFX;
    if (ri.state == R_PLAYING && ri.title[0]) {                 /* usually "Band - Song" */
        const char *dash = strstr(ri.title, " - ");
        song = ri.title;
        if (dash && dash > ri.title && dash[3]) { snprintf(band_name, sizeof band_name, "%.*s", (int)(dash - ri.title), ri.title); song = dash + 3; }
    }
    fit(f, sizeof f, F_BOLD, 28, song, room); text(F_BOLD, 28, f, x, band_name[0] ? 108 : 124, faded(C_TEXT), "mm");
    if (band_name[0]) { fit(f, sizeof f, F_SEMI, 20, band_name, room); text(F_SEMI, 20, f, x, 142, faded(C_DIM), "mm"); }
}

/* A color of the rainbow: 0 is red, then orange, yellow, green, blue and violet, and 1 is red again.
   Slightly softened, because pure colors smear on a tube TV. */
static u32 rainbow(float hue)
{
    float h = (hue - floorf(hue)) * 6, part[3];
    for (int k = 0; k < 3; k++) {                       /* red, green and blue peak a third of the way around from each other */
        float d = fabsf(fmodf(h + 6 - k * 2, 6) - 3) - 1;
        part[k] = d < 0 ? 0 : d > 1 ? 1 : d;
    }
    return RGB((int)(35 + 210 * part[0]), (int)(35 + 210 * part[1]), (int)(35 + 210 * part[2]));
}

/* Dots that break off the tops of the taller bars on a beat, float up and fade out. */
static void saver_sparks(float dt, float left)
{
    spark_wait -= dt;
    if (beat_hit && spark_wait <= 0) {
        spark_wait = 0.15f;
        for (int b = 0, i = 0; b < VBARS; b++) {
            if (bar_h[b] < 0.45f || rand() % 2) continue;
            while (i < SPARKS && sparks[i].life > 0) i++;
            if (i == SPARKS) break;
            sparks[i] = (Spark){ left + b * (BAR_W + BAR_GAP) + BAR_W / 2, FLOOR - bar_h[b] * BAR_MAX - 10,
                                 rnd(40, 80), rnd(-12, 12), rnd(0.6f, 1.1f), b };
        }
    }
    for (int i = 0; i < SPARKS; i++) {
        Spark *p = &sparks[i];
        if (p->life <= 0) continue;
        p->life -= dt; p->y -= p->speed * dt; p->x += p->drift * dt;
        if (p->life <= 0) continue;
        u32 c = rainbow(p->bar / (float)VBARS - saver_t * 0.08f);
        float see = p->life < 0.6f ? p->life / 0.6f : 1;
        rrect(p->x - 2 - OFX, p->y - 2, 5, 5, 2, (c & 0xFFFFFF00u) | (u32)(255 * see * saver_a));
    }
}

/* Bars across the middle of the screen with a cap that falls behind each one and a faint reflection under it,
   and the names above. The bars run through the rainbow from left to right, and the colors slowly slide along. */
static void saver_bars(float dt)
{
    float left = (W - (VBARS * BAR_W + (VBARS - 1) * BAR_GAP)) / 2;
    for (int b = 0; b < VBARS; b++) {
        float x = left + b * (BAR_W + BAR_GAP) - OFX, h = 6 + bar_h[b] * BAR_MAX;
        u32 c = rainbow(b / (float)VBARS - saver_t * 0.08f);
        if (bar_h[b] >= peak[b]) { peak[b] = bar_h[b]; peak_fall[b] = 0; }
        else {
            peak_fall[b] += 1.4f * dt; peak[b] -= peak_fall[b] * dt;
            if (peak[b] < bar_h[b]) peak[b] = bar_h[b];
        }
        rrect(x, FLOOR - h, BAR_W, h, 4, faded(c));
        rrect(x, FLOOR - (6 + peak[b] * BAR_MAX) - 6, BAR_W, 3, 1, faded(c));
        rrect(x, FLOOR + 4, BAR_W, h * 0.45f, 4, (c & 0xFFFFFF00u) | (u32)(60 * saver_a));
    }
    saver_sparks(dt, left);
    saver_names();                                  /* last, so the words stay on top */
}

static void saver_notes(float dt)
{
    static const u32 COL[3] = { C_ACC, C_TEXT, C_DIM };
    for (int i = 0; i < NOTES; i++) {
        Note *n = &notes[i];
        n->y -= n->speed * dt;
        if (n->y < -60) note_new(i, 480 + 60);
        float x = n->x + sinf(saver_t * 0.8f + n->sway) * 18;
        icon_c(I_NOTE + n->kind, x - OFX, n->y, n->size * (1 + 0.7f * pulse), faded(COL[n->color]), sinf(saver_t * 0.6f + n->sway) * 12);
    }
}

static void saver_draw(float dt, float alpha)
{
    saver_t += dt;
    saver_a = alpha < 1 ? alpha : 1;
    saver_listen(dt);
    screen_fill(faded(C_DARK));
    if (set_saver_style == 0) saver_bars(dt);
    else saver_notes(dt);
}
