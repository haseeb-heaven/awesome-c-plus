/* CLBG nbody — strict 1:1 port of benches/clbg-kernels/nbody (anomalyco/blood-benchmarks).
 * 5-body solar-system symplectic Euler integration in SoA layout. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "cplus/cplus.h"

#define PI 3.141592653589793
#define SOLAR_MASS (4.0 * PI * PI)
#define DAYS_PER_YEAR 365.24

typedef struct {
    double x[5];
    double y[5];
    double z[5];
    double vx[5];
    double vy[5];
    double vz[5];
    double mass[5];
} System;

static System init_system(void) {
    System s = {
        {0.0, 4.84143144246472090e+00, 8.34336671824457987e+00, 1.28943695621391310e+01, 1.53796971148509165e+01},
        {0.0, -1.16032004402742839e+00, 4.12479856412430479e+00, -1.51111514016986312e+01, -2.59193146099879641e+01},
        {0.0, -1.03622044471123109e-01, -4.03523417114321381e-01, -2.23307578892655734e-01, 1.79258772950371181e-01},
        {0.0, 1.66007664274403694e-03 * DAYS_PER_YEAR, -2.76742510726862411e-03 * DAYS_PER_YEAR, 2.96460137564761618e-03 * DAYS_PER_YEAR, 2.68067772490389322e-03 * DAYS_PER_YEAR},
        {0.0, 7.69901118419740425e-03 * DAYS_PER_YEAR, 4.99852801234917238e-03 * DAYS_PER_YEAR, 2.37847173959480950e-03 * DAYS_PER_YEAR, 1.62824170038242295e-03 * DAYS_PER_YEAR},
        {0.0, -6.90460016972063023e-05 * DAYS_PER_YEAR, 2.30417297573763929e-05 * DAYS_PER_YEAR, -2.96589568540237556e-05 * DAYS_PER_YEAR, -9.51592254519715870e-05 * DAYS_PER_YEAR},
        {SOLAR_MASS, 9.54791938424326609e-04 * SOLAR_MASS, 2.85885980666130812e-04 * SOLAR_MASS, 4.36624404335156298e-05 * SOLAR_MASS, 5.15138902046611451e-05 * SOLAR_MASS}
    };
    return s;
}

static void offset_momentum(System *sp) {
    System s = *sp;
    double px = 0.0, py = 0.0, pz = 0.0;
    for (int i = 0; i < 5; i++) {
        px += s.vx[i] * s.mass[i];
        py += s.vy[i] * s.mass[i];
        pz += s.vz[i] * s.mass[i];
    }
    s.vx[0] = -px / SOLAR_MASS;
    s.vy[0] = -py / SOLAR_MASS;
    s.vz[0] = -pz / SOLAR_MASS;
    *sp = s;
}

static double energy(const System *sp) {
    System s = *sp;
    double e = 0.0;
    for (int i = 0; i < 5; i++) {
        e += 0.5 * s.mass[i] * (s.vx[i] * s.vx[i] + s.vy[i] * s.vy[i] + s.vz[i] * s.vz[i]);
        for (int j = i + 1; j < 5; j++) {
            double dx = s.x[i] - s.x[j];
            double dy = s.y[i] - s.y[j];
            double dz = s.z[i] - s.z[j];
            double dist = sqrt(dx * dx + dy * dy + dz * dz);
            e -= (s.mass[i] * s.mass[j]) / dist;
        }
    }
    return e;
}

static System advance_steps(System s, uint64_t n, double dt) {
    for (uint64_t step = 0; step < n; step++) {
        for (int i = 0; i < 5; i++) {
            double xi = s.x[i], yi = s.y[i], zi = s.z[i], mi = s.mass[i];
            for (int j = i + 1; j < 5; j++) {
                double dx = xi - s.x[j], dy = yi - s.y[j], dz = zi - s.z[j];
                double dsquared = dx * dx + dy * dy + dz * dz;
                double distance = sqrt(dsquared);
                double mag = dt / (dsquared * distance);
                double mjm = s.mass[j] * mag;
                double mim = mi * mag;
                s.vx[i] -= dx * mjm; s.vy[i] -= dy * mjm; s.vz[i] -= dz * mjm;
                s.vx[j] += dx * mim; s.vy[j] += dy * mim; s.vz[j] += dz * mim;
            }
        }
        for (int i = 0; i < 5; i++) {
            s.x[i] += dt * s.vx[i];
            s.y[i] += dt * s.vy[i];
            s.z[i] += dt * s.vz[i];
        }
    }
    return s;
}

int main(int argc, char **argv) {
    uint64_t n = (argc > 1) ? strtoull(argv[1], NULL, 10) : 5000000ULL;
    System s = init_system();
    offset_momentum(&s);
    printf("%.9f\n", energy(&s));
    s = advance_steps(s, n, 0.01);
    printf("%.9f\n", energy(&s));
    return 0;
}
