#pragma once
#include <Python.h>
#include <cmath>
#include <cstdint>

// Adapter bounds retain exact integer conversion and partial sums. Unusual
// numeric types and huge/nonfinite terms keep the Python reference behavior.
inline bool bounded_number(PyObject *value, double &result, uint8_t &floating) {
    if (value && PyFloat_CheckExact(value)) {
        result = PyFloat_AS_DOUBLE(value); floating = 1;
        return std::isfinite(result);
    }
    if (value && PyLong_CheckExact(value)) {
        int overflow = 0;
        long n = PyLong_AsLongAndOverflow(value, &overflow);
        if (overflow || n < -(1L << 26) || n > (1L << 26)) return false;
        result = static_cast<double>(n); floating = 0; return true;
    }
    return false;
}
