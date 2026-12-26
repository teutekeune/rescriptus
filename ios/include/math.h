/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
#define INFINITY __builtin_inff()
#define NAN __builtin_nanf("")
#define HUGE_VAL __builtin_huge_val()
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define signbit(x) __builtin_signbit(x)
#define isnormal(x) __builtin_isnormal(x)
#define FP_NAN 1
#define FP_INFINITE 2
#define FP_ZERO 3
#define FP_NORMAL 4
#define FP_SUBNORMAL 5
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
double fabs(double); float fabsf(float); double sqrt(double); float sqrtf(float);
double frexp(double, int *); double ldexp(double, int); double scalbn(double, int); float scalbnf(float, int);
double nearbyint(double); float nearbyintf(float); double rint(double); float rintf(float);
double floor(double); float floorf(float); double ceil(double); float ceilf(float);
double trunc(double); float truncf(float); double round(double); float roundf(float);
double fma(double, double, double); float fmaf(float, float, float);
double nextafter(double, double); float nextafterf(float, float);
double copysign(double, double); float copysignf(float, float);
double fmax(double, double); double fmin(double, double);
float fmaxf(float, float); float fminf(float, float);
double pow(double, double); float powf(float, float);
double exp2(double); float exp2f(float); double log2(double); float log2f(float);
float ldexpf(float, int); double modf(double, double *);
