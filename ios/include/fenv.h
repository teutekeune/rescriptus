/* minimal Darwin armv7 declarations for rescriptus; not an SDK */
#pragma once
/* values are the ARM FPSCR bits */
#define FE_INVALID    0x01
#define FE_DIVBYZERO  0x02
#define FE_OVERFLOW   0x04
#define FE_UNDERFLOW  0x08
#define FE_INEXACT    0x10
#define FE_ALL_EXCEPT 0x1f
#define FE_TONEAREST  0x000000
#define FE_UPWARD     0x400000
#define FE_DOWNWARD   0x800000
#define FE_TOWARDZERO 0xC00000
int fegetround(void); int fesetround(int);
int feclearexcept(int); int fetestexcept(int); int feraiseexcept(int);
/* opaque here; deliberately no smaller than the system's */
typedef struct { unsigned int __opaque[16]; } fenv_t;
int fegetenv(fenv_t *); int fesetenv(const fenv_t *); int feholdexcept(fenv_t *);
int feupdateenv(const fenv_t *);
