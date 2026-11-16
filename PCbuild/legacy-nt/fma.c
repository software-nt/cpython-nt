/*
 * Binary64 fused multiply-add for the x87 legacy Windows build.
 * Product and addend alignment adapted from musl src/math/fma.c
 * (blob adfadca8c256fb0ecbd354ea3f3bc454a7430690). See fma.LICENSE.
 */

#include <stdbool.h>
#include <stdint.h>

#define SIGN_BIT (UINT64_C(1) << 63)
#define IMPLICIT_BIT (UINT64_C(1) << 52)
#define FRACTION_MASK (IMPLICIT_BIT - 1)
#define INFINITY_BITS (UINT64_C(0x7ff) << 52)

typedef union {
    double value;
    uint64_t bits;
} Binary64;

typedef struct {
    uint64_t significand;
    int exponent;
} FiniteDouble;

/* Normalize a finite nonzero absolute value to a 53-bit significand
   followed by one zero bit. */
static FiniteDouble
normalize(uint64_t bits)
{
    int exponent = (int)(bits >> 52);
    uint64_t significand = bits & FRACTION_MASK;
    if (exponent == 0) {
        int shift = __builtin_clzll(significand) - 11;
        significand <<= shift;
        exponent = 1 - shift;
    }
    else {
        significand |= IMPLICIT_BIT;
    }
    return (FiniteDouble){significand << 1, exponent - 1023 - 53};
}

static void
multiply(uint64_t x, uint64_t y, uint64_t *high, uint64_t *low)
{
    uint64_t xlow = (uint32_t)x, xhigh = x >> 32;
    uint64_t ylow = (uint32_t)y, yhigh = y >> 32;
    uint64_t low_product = xlow * ylow;
    uint64_t cross_product = xlow * yhigh + xhigh * ylow;
    *low = low_product + (cross_product << 32);
    *high = xhigh * yhigh + (cross_product >> 32) + (*low < low_product);
}

/* Rounding control bits in the x87 control word. */
enum Rounding {
    ROUND_NEAREST,
    ROUND_DOWN,
    ROUND_UP,
    ROUND_ZERO,
};

static enum Rounding
rounding_mode(void)
{
    unsigned short control;
    __asm__ __volatile__("fnstcw %0" : "=m"(control));
    return (control >> 10) & 3;
}

/* significand has 63 bits, with any further bits combined in bit zero.
   Pack the rounded double directly to avoid double rounding on x87. */
static double
round_result(uint64_t significand, int exponent, uint64_t sign,
             enum Rounding mode)
{
    int top_exponent = exponent + 62;
    int shift = top_exponent < -1022 ? -1074 - exponent : 10;
    uint64_t rounded = 0;
    bool increment = false;
    bool away_from_zero = mode == (sign ? ROUND_DOWN : ROUND_UP);
    if (shift < 64) {
        uint64_t halfway = UINT64_C(1) << (shift - 1);
        uint64_t discarded = significand & ((halfway << 1) - 1);
        rounded = significand >> shift;
        if (mode == ROUND_NEAREST) {
            increment = discarded > halfway ||
                        (discarded == halfway && (rounded & 1));
        }
        else {
            increment = away_from_zero && discarded != 0;
        }
    }
    else {
        increment = away_from_zero;
    }
    rounded += increment;
    if (top_exponent >= -1022) {
        top_exponent += (int)(rounded >> 53);
        if (top_exponent > 1023) {
            bool to_infinity = mode == ROUND_NEAREST || away_from_zero;
            rounded = INFINITY_BITS - !to_infinity;
        }
        else {
            rounded = ((uint64_t)(top_exponent + 1023) << 52) |
                      (rounded & FRACTION_MASK);
        }
    }
    return (Binary64){.bits = sign | rounded}.value;
}

double
_Py_LegacyFma(double x, double y, double z)
{
    uint64_t xbits = (Binary64){.value = x}.bits;
    uint64_t ybits = (Binary64){.value = y}.bits;
    uint64_t zbits = (Binary64){.value = z}.bits;
    uint64_t xabs = xbits & ~SIGN_BIT;
    uint64_t yabs = ybits & ~SIGN_BIT;
    uint64_t zabs = zbits & ~SIGN_BIT;
    if (xabs >= INFINITY_BITS || yabs >= INFINITY_BITS) {
        return x * y + z;
    }
    if (zabs >= INFINITY_BITS) {
        return z;
    }

    enum Rounding mode = rounding_mode();
    uint64_t sign = (xbits ^ ybits) & SIGN_BIT;
    uint64_t zsign = zbits & SIGN_BIT;
    if (xabs == 0 || yabs == 0) {
        if (zabs != 0 || sign == zsign) {
            return z;
        }
        return mode == ROUND_DOWN ? -0.0 : 0.0;
    }

    FiniteDouble nx = normalize(xabs);
    FiniteDouble ny = normalize(yabs);
    uint64_t high, low;
    multiply(nx.significand, ny.significand, &high, &low);
    int exponent = nx.exponent + ny.exponent;

    if (zabs != 0) {
        FiniteDouble nz = normalize(zabs);
        uint64_t zhigh = 0, zlow = nz.significand;
        int shift = nz.exponent - exponent;

        /* Align in two 64-bit words. A right shift preserves all dropped
           bits as a sticky bit in the low word. */
        if (shift > 0 && shift < 64) {
            zhigh = zlow >> (64 - shift);
            zlow <<= shift;
        }
        else if (shift >= 64) {
            zhigh = zlow;
            zlow = 0;
            exponent = nz.exponent - 64;
            shift -= 64;
            if (shift >= 64) {
                low = 1;
                high = 0;
            }
            else if (shift > 0) {
                low = (high << (64 - shift)) | (low >> shift) |
                      ((low << (64 - shift)) != 0);
                high >>= shift;
            }
        }
        else if (shift < 0) {
            shift = -shift;
            zlow = shift >= 64 ? 1 :
                (zlow >> shift) | ((zlow << (64 - shift)) != 0);
        }

        if (sign == zsign) {
            low += zlow;
            high += zhigh + (low < zlow);
        }
        else {
            uint64_t old_low = low;
            low -= zlow;
            high -= zhigh + (old_low < zlow);
            if (high & SIGN_BIT) {
                low = -low;
                high = -high - (low != 0);
                sign = zsign;
            }
        }
    }

    /* Keep the top 63 bits of the magnitude, including a sticky bit. */
    if (high != 0) {
        int shift = __builtin_clzll(high) - 1;
        high = (high << shift) | (low >> (64 - shift)) |
               ((low << shift) != 0);
        exponent += 64 - shift;
    }
    else if (low != 0) {
        int shift = __builtin_clzll(low) - 1;
        high = shift < 0 ? (low >> 1) | (low & 1) : low << shift;
        exponent -= shift;
    }
    else {
        return mode == ROUND_DOWN ? -0.0 : 0.0;
    }
    return round_result(high, exponent, sign, mode);
}
