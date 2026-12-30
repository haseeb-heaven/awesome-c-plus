#ifndef _SHIM_MATH_H
#define _SHIM_MATH_H

#define HUGE_VAL 1e999
#define INFINITY 1e999
#define NAN (0.0 / 0.0)
#define M_PI 3.14159265358979323846
#define M_E 2.71828182845904523536
#define isfinite(x) __builtin_isfinite(x)
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf_sign(x)

double fabs(double x);
float fabsf(float x);
double floor(double x);
float floorf(float x);
double ceil(double x);
float ceilf(float x);
double trunc(double x);
float truncf(float x);
double round(double x);
float roundf(float x);
long long llround(double x);
long long llroundf(float x);
long lround(double x);
double sqrt(double x);
float sqrtf(float x);
double fmin(double a, double b);
float fminf(float a, float b);
double fmax(double a, double b);
float fmaxf(float a, float b);
double fmod(double a, double b);
float fmodf(float a, float b);
double sin(double x);
float sinf(float x);
double cos(double x);
float cosf(float x);
double tan(double x);
float tanf(float x);
double asin(double x);
float asinf(float x);
double acos(double x);
float acosf(float x);
double atan(double x);
float atanf(float x);
double atan2(double y, double x);
float atan2f(float y, float x);
double exp(double x);
float expf(float x);
double log(double x);
float logf(float x);
double log2(double x);
float log2f(float x);
double log10(double x);
float log10f(float x);
double pow(double x, double y);
float powf(float x, float y);
double hypot(double x, double y);
float hypotf(float x, float y);
double copysign(double x, double y);
float copysignf(float x, float y);
double ldexp(double x, int e);
double frexp(double x, int *e);
#endif
