/*
 * madeira-bcd: x64 bodies for ucrtbase's floor and sqrt exports
 * (tools/patch-wine-ucrtbase-x64-math.py; shipped as ucrtbase-x64math.dll,
 * used only with env.MADEIRA_UCRT_X64_MATH = 1).
 *
 * An x64 caller of an ARM64EC export leaves the emulator for the native body;
 * for these one-instruction functions that transition is nearly all the cost.
 * lld uses EXP+#<export name> as the export's x64 thunk when an object defines
 * it, and still redirects ARM64EC callers to the native bodies.
 */

#if 0
#pragma makedep arm64ec_x64
#endif

#ifdef __arm64ec_x64__

#include "wine/asm.h"

/* toward minus infinity, precision exception suppressed: Wine's floor
 * (musl) for every input but a signalling NaN, which comes back quiet */
#define X64_FLOOR "roundsd $9,%xmm0,%xmm0\n\tret"

/* x >= 0 and +inf: the result of Wine's MSVCRT_sqrt; negative x and NaN
 * (ucomisd sets CF for both) go on to it for errno and _matherr */
#define X64_SQRT  "xorpd %xmm1,%xmm1\n\t" \
                  "ucomisd %xmm1,%xmm0\n\t" \
                  "jb 1f\n\t" \
                  "sqrtsd %xmm0,%xmm0\n\t" \
                  "ret\n" \
                  "1:\tjmp \"#MSVCRT_sqrt\""

__ASM_GLOBAL_FUNC( "EXP+#floor", X64_FLOOR )
__ASM_GLOBAL_FUNC( "EXP+#_o_floor", X64_FLOOR )
__ASM_GLOBAL_FUNC( "EXP+#sqrt", X64_SQRT )
__ASM_GLOBAL_FUNC( "EXP+#_o_sqrt", X64_SQRT )

#endif  /* __arm64ec_x64__ */
