/* SPDX-License-Identifier: MPL-2.0 */
/* bt/br/bt_rate.c: 2499 frames out of 2500, a sine's pitch right for 44,100 and its level and residue, silence as silence */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include "../../bt/br/bt_rate.c"
#define N 250000
static int16_t y[N][2];
int main(void)
{
    static const double F[] = {100, 1000, 5000, 10000, 15000, 18000}, RES[] = {-68, -66, -62, -60, -55, -20};
    struct bt_rate s;
    int bad = 0;
    for (int j = 0; j < 6; j++) {
        int n = 0;
        double a = 0, b = 0, e = 0, p = 0, w = 2 * M_PI * F[j] / 44100.0;
        bt_rate_init(&s);
        for (int i = 0; i < N; i++)
            n += bt_rate_put(&s, (int)lrint(16000 * sin(2 * M_PI * F[j] * i / (24e6 / 544))), 0, y[n]);
        for (int i = 1000; i < n; i++)              /* (least squares at the frequency it should be) */
            a += y[i][0] * sin(w * i), b += y[i][0] * cos(w * i);
        a *= 2.0 / (n - 1000), b *= 2.0 / (n - 1000);
        for (int i = 1000; i < n; i++) {
            double m = a * sin(w * i) + b * cos(w * i);
            e += (y[i][0] - m) * (y[i][0] - m), p += m * m;
        }
        double db = 10 * log10(e / p), lv = 20 * log10(sqrt(a * a + b * b) / 16000);
        int ok = n == N / 2500 * 2499 && db < RES[j] && fabs(lv) < (F[j] > 15000 ? 2.5 : 0.6);
        printf("%6.0f Hz: %d frames, level %+.2f dB, the rest %.1f dB %s\n", F[j], n, lv, db, ok ? "ok" : "FAIL");
        bad |= !ok;
    }
    bt_rate_init(&s);
    for (int i = 0; i < 6000; i++) {
        int16_t o[2] = {0, 0};
        if (bt_rate_put(&s, 0, 0, o) && (o[0] || o[1]))
            bad = 1;
    }
    printf(bad ? "BT RATE TEST FAILED\n" : "bt rate test passed\n");
    return bad;
}
