/* Electric sitar, prototype for the pedal: float, one pass per sample, no allocation.
 *
 * bridge   The string wraps onto a flat bridge and gets shorter and longer as it swings: the string's own sound,
 *          read through a delay that its swing moves (BEND, more on a hard pick). No clipping: a first version made
 *          a pulse per cycle instead and sounded like a fuzz. PULSE keeps a little of that, 0 = none.
 *          It gets the string below SRC_LP only: higher overtones of a guitar string run sharp and would beat
 *          against the exact ones made here, which sounds like dirt.
 * echo     The same again 1/h of a cycle later: peaks at harmonics h, 2h.. and the dips between them that the record
 *          shows; h glides down while the note rings.
 * smear    All-passes: high overtones arrive at other times than low ones, as on a stiff string.
 * sustain  The bridge sound turned up again while the note fades, 9 dB at most: a slow gain, no distortion.
 * strings  Sympathetic strings: tuned loops, quietly, behind the note.
 * body     The guitar itself, low end cut.
 */
#include <math.h>
#include <string.h>
#define SR 48000.0f
#define N 1024
#define S 6
enum { BEND, BEND_DECAY, PULSE, H_START, H_END, H_TAU, ECHO, LEVEL, HP, LP, TONE_HZ, TONE_DB, SMEAR, BODY, BODY_HP, STRINGS, S_FB, S_DAMP, SUSTAIN, SRC_LP, PARAMS };
#define AP 12
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } bq_t;
static float bq(bq_t *f, float x) { float y = f->b0 * x + f->z1; f->z1 = f->b1 * x - f->a1 * y + f->z2; f->z2 = f->b2 * x - f->a2 * y; return y; }
static bq_t rbj(int t, float hz, float q, float db) { /* 0 low-pass, 1 high-pass, 2 peak */
    float w = 6.2831853f * hz / SR, c = cosf(w), al = sinf(w) / (2 * q), A = powf(10, db / 40), a0; bq_t f = {0};
    if (t == 2) { a0 = 1 + al / A; f.b0 = (1 + al * A) / a0; f.b1 = f.a1 = -2 * c / a0; f.b2 = (1 - al * A) / a0; f.a2 = (1 - al / A) / a0; return f; }
    a0 = 1 + al; f.b1 = (t ? -(1 + c) : 1 - c) / a0; f.b0 = f.b2 = (t ? 1 + c : 1 - c) / 2 / a0; f.a1 = -2 * c / a0; f.a2 = (1 - al) / a0; return f;
}
/* Pitch: every 5 ms, 20 ms of the string at 6 kHz against itself 8 to 80 samples later (75 to 750 Hz). The pedal's
 * tuner needs about 100 ms for a new note, too slow here. A chord or noise (nothing repeats) keeps the last pitch. */
#define TN 256
#define TW 120
typedef struct { float r[TN], per; bq_t a, b; unsigned w; int c; } track_t;
static void track(track_t *t, float x) {
    x = bq(&t->b, bq(&t->a, x));
    if (++t->c & 7) return;
    t->r[t->w++ & (TN - 1)] = x;
    if (t->w % 30) return;
    float c[83], top = 0; const unsigned e = t->w - 1;
    for (int l = 7; l < 83; l++) {
        float xy = 0, en = 1e-9f;
        for (int i = 0; i < TW; i++) { float u = t->r[(e - i) & (TN - 1)], v = t->r[(e - i - l) & (TN - 1)]; xy += u * v; en += u * u + v * v; }
        c[l] = 2 * xy / en;
    }
    for (int l = 8; l < 82; l++) if (c[l] > c[l - 1] && c[l] >= c[l + 1] && c[l] > top) top = c[l];
    if (top < .5f) return;
    for (int l = 8; l < 82; l++) if (c[l] > c[l - 1] && c[l] >= c[l + 1] && c[l] > .75f * top) {
        t->per = 8 * (l + .5f * (c[l - 1] - c[l + 1]) / (c[l - 1] - 2 * c[l] + c[l + 1])); return;
    }
}
/* f0: the pitch per sample when it is known (for fitting), 0 = none yet; NULL = track it. out_hz: what was tracked, or NULL. */
void sitar(const float *x, const float *f0, float *y, int n, const float *p, const float *string_hz, float *out_hz) {
    static track_t tr; memset(&tr, 0, sizeof tr); tr.a = rbj(0, 1000, .54f, 0); tr.b = rbj(0, 1000, 1.3f, 0);
    static float in[N], d[N], sb[S][N]; memset(in, 0, sizeof in); memset(d, 0, sizeof d); memset(sb, 0, sizeof sb);
    float slp[S] = {0}, pk = 1e-4f, top = 1e-4f, slow = 1e-4f, fast = 1e-4f, h = p[H_END], per = SR / 130.0f, dc = 0, az[AP] = {0}, gain = 1;
    bq_t sw = rbj(0, 500, .6f, 0), hp = rbj(1, p[HP], .7f, 0), l1 = rbj(0, p[LP], .54f, 0), l2 = rbj(0, p[LP], 1.3f, 0);
    bq_t tn = rbj(2, p[TONE_HZ], .8f, p[TONE_DB]), bh = rbj(1, p[BODY_HP], .7f, 0), bl = rbj(0, 2500, .7f, 0);
    const float gl = 1 - expf(-1 / (p[H_TAU] * SR)), dp = expf(-1 / (.030f * SR)), dt = expf(-1 / (.6f * SR));
    const float af = 1 - expf(-1 / (.004f * SR)), as = 1 - expf(-1 / (.060f * SR));
    bq_t s1 = rbj(0, p[SRC_LP], .54f, 0), s2 = rbj(0, p[SRC_LP], 1.3f, 0);
    unsigned w = 0;
    for (int i = 0; i < n; i++, w++) {
        const float a = fabsf(x[i]), v = bq(&sw, x[i]);
        pk = fmaxf(fmaxf(fabsf(v), pk * dp), 3e-4f); top = fmaxf(pk, top * dt);
        fast += (a - fast) * af; slow += (a - slow) * as;
        if (fast > 1.8f * slow && fast > 2e-3f) h += (p[H_START] - h) * .004f; /* a pick */
        h += (p[H_END] - h) * gl;
        if (!f0) track(&tr, x[i]);
        const float to = f0 ? (f0[i] > 0 ? SR / f0[i] : 0) : tr.per;
        if (to > 0) per += (to - per) * .003f;
        if (out_hz) out_hz[i] = to > 0 ? SR / to : 0;
        in[w & (N - 1)] = bq(&s2, bq(&s1, x[i]));
        /* the bridge: BEND is samples of delay either way at the pick */
        float t = p[BEND] * (1 + v / pk * powf(pk / top, p[BEND_DECAY])) + 1; int k = (int)t; float fr = t - k;
        float o = (v / pk - .6f) * 2.5f; o = o > 0 ? o * o * pk : 0; dc += (o - dc) * .002f;
        d[w & (N - 1)] = in[(w - k) & (N - 1)] * (1 - fr) + in[(w - k - 1) & (N - 1)] * fr + (o - dc) * p[PULSE];
        t = per / h; k = (int)t; fr = t - k;
        float e = d[w & (N - 1)] + p[ECHO] * (d[(w - k) & (N - 1)] * (1 - fr) + d[(w - k - 1) & (N - 1)] * fr);
        e = bq(&tn, bq(&l2, bq(&l1, bq(&hp, e)))) * p[LEVEL];
        gain += (fminf(powf(top / pk, p[SUSTAIN]), 2.8f) - gain) * .002f; e *= gain;
        for (int j = 0; j < AP; j++) { const float u = e - p[SMEAR] * az[j]; e = az[j] + p[SMEAR] * u; az[j] = u; }
        float s = 0;
        for (int j = 0; j < S; j++) {
            const float ln = SR / string_hz[j] - .5f; const int m = (int)ln; const float q = ln - m;
            const float r = sb[j][(w - m) & (N - 1)] * (1 - q) + sb[j][(w - m - 1) & (N - 1)] * q;
            slp[j] += (r - slp[j]) * p[S_DAMP]; sb[j][w & (N - 1)] = e * .2f + slp[j] * p[S_FB]; s += r;
        }
        y[i] = bq(&bl, bq(&bh, x[i])) * p[BODY] + e + s * p[STRINGS];
    }
}
