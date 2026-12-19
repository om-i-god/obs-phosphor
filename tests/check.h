/* Minimal test macros. Each tests/test_*.c is its own executable with its own main(). */
#pragma once
#include <math.h>
#include <stdio.h>

static int ph_check_fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ph_check_fails++; } } while (0)
#define CHECK_NEAR(a, b, tol) do { double a_ = (a), b_ = (b); if (!(fabs(a_ - b_) <= (tol))) { \
  printf("FAIL %s:%d: %s = %g, want %g +- %g\n", __FILE__, __LINE__, #a, a_, b_, (double)(tol)); ph_check_fails++; } } while (0)
#define CHECK_DONE(name) do { printf(ph_check_fails ? "%s FAILED (%d)\n" : "%s passed\n", name, ph_check_fails); \
  return ph_check_fails ? 1 : 0; } while (0)
