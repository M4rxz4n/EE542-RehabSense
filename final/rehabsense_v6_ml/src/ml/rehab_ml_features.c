/*
 * rehab_ml_features.c - streaming per-repetition features.
 * Mirrors rehabml/features.py::rep_features(). If you change one, change the other,
 * then re-run `python run_pipeline.py export-c` - the parity test will catch drift.
 */
#include "rehab_ml.h"

#include <math.h>
#include <string.h>

/* ~20 KB. On the ESP32-S3 this can go to PSRAM with EXT_RAM_BSS_ATTR if SRAM is tight. */
static rml_sample_t s_ring[RML_RING];
static uint32_t s_count;          /* samples pushed since reset (absolute index of next) */
static uint32_t s_rep_start;      /* absolute index of the rep's first sample */
static int      s_in_rep;

#define AT(i) (s_ring[(i) % RML_RING])

void rml_reset(void) { s_count = 0; s_in_rep = 0; }

void rml_push(const rml_sample_t *s)
{
    s_ring[s_count % RML_RING] = *s;
    s_count++;
}

/* Called on the tick that leaves READY. Walks back to the last sample at or below the
 * finish threshold, exactly as segment_reps() does, so the window covers the whole rise. */
void rml_rep_begin(void)
{
    if (s_count == 0) return;
    uint32_t i = s_count - 1;
    uint32_t oldest = (s_count > RML_RING) ? s_count - RML_RING : 0;
    while (i > oldest && AT(i).angle_deg > RML_FINISH_DEG) i--;
    s_rep_start = i;
    s_in_rep = 1;
}

void rml_rep_abort(void) { s_in_rep = 0; }

static int longest_run_above(uint32_t a, int n, int field, float thr)
{
    int best = 0, cur = 0;
    for (int k = 0; k < n; k++) {
        const rml_sample_t *s = &AT(a + k);
        float v = field == 0 ? s->gyro_dps : s->act;
        cur = (v > thr) ? cur + 1 : 0;
        if (cur > best) best = cur;
    }
    return best;
}

/* scipy.signal.find_peaks(x, height=h, distance=d): local maxima incl. plateau midpoints,
 * height filter, then greedy removal by descending height. */
#define RML_MAX_PEAKS 128
static int count_peaks(const float *x, int n, float h, int d)
{
    static int pk[RML_MAX_PEAKS];   /* static: keep the 6 kB analysis stack free */
    int np_ = 0;
    int i = 1;
    while (i < n - 1 && np_ < RML_MAX_PEAKS) {
        if (x[i - 1] < x[i]) {
            int ahead = i + 1;
            while (ahead < n - 1 && x[ahead] == x[i]) ahead++;
            if (x[ahead] < x[i]) {
                int mid = (i + ahead - 1) / 2;
                if (x[mid] >= h) pk[np_++] = mid;
                i = ahead;
            }
        }
        i++;
    }
    if (np_ == 0) return 0;
    static uint8_t keep[RML_MAX_PEAKS];
    static int order[RML_MAX_PEAKS];
    for (int k = 0; k < np_; k++) { keep[k] = 1; order[k] = k; }
    for (int a = 1; a < np_; a++) {                 /* insertion sort by height, ascending */
        int v = order[a], b = a - 1;
        while (b >= 0 && x[pk[order[b]]] > x[pk[v]]) { order[b + 1] = order[b]; b--; }
        order[b + 1] = v;
    }
    for (int r = np_ - 1; r >= 0; r--) {
        int j = order[r];
        if (!keep[j]) continue;
        for (int k = j - 1; k >= 0 && pk[j] - pk[k] < d; k--) keep[k] = 0;
        for (int k = j + 1; k < np_ && pk[k] - pk[j] < d; k++) keep[k] = 0;
    }
    int c = 0;
    for (int k = 0; k < np_; k++) c += keep[k];
    return c;
}

int rml_rep_end(float mdf_ref, float f[RML_N_FEATURES])
{
    if (!s_in_rep || s_count == 0) return 0;
    s_in_rep = 0;
    const uint32_t a = s_rep_start;
    const int n = (int)(s_count - a);
    if (n < 3 || n > RML_RING) return 0;
    const float fs = RML_FS_HZ;

    /* pass 1: peak angle and its index (first maximum, as np.argmax) */
    int pk = 0; float amax = AT(a).angle_deg;
    for (int k = 1; k < n; k++) if (AT(a + k).angle_deg > amax) { amax = AT(a + k).angle_deg; pk = k; }

    float conc_vmax = -INFINITY, ecc_vmin = INFINITY; int conc_arg = 0;
    float sp_max = 0, sp_sum = 0, sp_sq = 0;
    float dev_max = -INFINITY, dev_sum = 0, tr_max = -INFINITY, tr_sum = 0;
    float g_max = -INFINITY, g_sum = 0;
    float e_max = -INFINITY, e_sum = 0, e_conc = 0, e_ecc = 0; int e_arg = 0;
    float act_sum = 0, mdf_sum = 0; int mdf_n = 0;
    static float sp[RML_RING];

    for (int k = 0; k < n; k++) {
        const rml_sample_t *s = &AT(a + k);
        if (k <= pk && s->vel_dps > conc_vmax) { conc_vmax = s->vel_dps; conc_arg = k; }
        if (k >= pk && s->vel_dps < ecc_vmin) ecc_vmin = s->vel_dps;
        sp[k] = fabsf(s->vel_dps);
        if (sp[k] > sp_max) sp_max = sp[k];
        sp_sum += sp[k];
        if (s->dev_deg > dev_max) dev_max = s->dev_deg;
        if (s->trunk_deg > tr_max) tr_max = s->trunk_deg;
        if (s->gyro_dps > g_max) g_max = s->gyro_dps;
        dev_sum += s->dev_deg;
        tr_sum += s->trunk_deg;
        g_sum += s->gyro_dps;
        if (s->env > e_max) { e_max = s->env; e_arg = k; }
        e_sum += s->env;
        if (k <= pk) e_conc += s->env;
        if (k >= pk) e_ecc += s->env;
        act_sum += s->act;
        if (s->act > 0.5f) { mdf_sum += s->mdf_hz; mdf_n++; }
    }
    const float sp_mean = sp_sum / n;
    for (int k = 0; k < n; k++) { float dlt = sp[k] - sp_mean; sp_sq += dlt * dlt; }
    const float env_mean = e_sum / n;

    f[RML_F_PEAK_ANGLE]         = amax;
    f[RML_F_DURATION_S]         = (n - 1) / fs;
    f[RML_F_TIME_TO_PEAK_FRAC]  = (float)pk / (float)(n - 1 > 1 ? n - 1 : 1);
    f[RML_F_CONC_VEL_MAX]       = pk > 0 ? conc_vmax : 0.0f;
    f[RML_F_ECC_VEL_MAX]        = pk < n - 1 ? -ecc_vmin : 0.0f;
    f[RML_F_PEAK_VEL_TIME_FRAC] = pk > 0 ? (float)conc_arg / (float)pk : 0.0f;
    f[RML_F_VEL_PEAKS]          = (float)count_peaks(sp, n, sp_max > 0 ? 0.10f * sp_max : 1.0f,
                                                     (int)(0.15f * fs));
    f[RML_F_VEL_CV]             = sqrtf(sp_sq / n) / (sp_mean + 1e-6f);

    f[RML_F_DEV_MAX]            = dev_max;
    f[RML_F_DEV_MEAN]           = dev_sum / n;
    f[RML_F_DEV_AT_PEAK]        = AT(a + pk).dev_deg;
    f[RML_F_TRUNK_MAX]          = tr_max;
    f[RML_F_TRUNK_MEAN]         = tr_sum / n;
    f[RML_F_GYRO_MAX]           = g_max;
    f[RML_F_GYRO_MEAN]          = g_sum / n;
    f[RML_F_GYRO_ABOVE_S]       = longest_run_above(a, n, 0, RML_SWING_DPS) / fs;

    f[RML_F_ENV_MEAN]           = env_mean;
    f[RML_F_ENV_MAX]            = e_max;
    f[RML_F_ENV_AREA]           = e_sum / fs;
    f[RML_F_ENV_PEAK_TIME_FRAC] = (float)e_arg / (float)(n - 1 > 1 ? n - 1 : 1);
    f[RML_F_ENV_CONC_ECC_RATIO] = (e_conc / (pk + 1)) / (e_ecc / (n - pk) + 1e-3f);
    f[RML_F_ENV_PER_DEG]        = 100.0f * env_mean / (amax > 1.0f ? amax : 1.0f);
    f[RML_F_ACT_FRAC]           = act_sum / n;
    f[RML_F_ACT_LONGEST_S]      = longest_run_above(a, n, 1, 0.5f) / fs;
    f[RML_F_MDF_MEAN]           = mdf_n ? mdf_sum / mdf_n : NAN;
    f[RML_F_MDF_REL]            = (mdf_n && mdf_ref > 0) ? (mdf_sum / mdf_n) / mdf_ref : NAN;
    return n;
}
