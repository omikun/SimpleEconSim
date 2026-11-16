#pragma once
#include <Python.h>
#include <cmath>
#include <cstdint>

// Preserve Python 3.13 sum semantics, including empty/int results, float
// compensation, and the distinct treatment of integers following a float.
// Deliberately no reassociation, fast-math, parallel reduction or FMA.
struct OrderedSum {
    double high = 0, correction = 0;
    int64_t integer = 0;
    bool floating = false;
    void add(double value, bool is_float) {
        if (!floating && !is_float) { integer += static_cast<int64_t>(value); return; }
        if (!floating) {
            floating = true;
            high = static_cast<double>(integer) + value;
            return;
        }
        if (!is_float) { high += value; return; }
        double next = high + value;
        correction += std::fabs(high) >= std::fabs(value)
                    ? (high - next) + value : (value - next) + high;
        high = next;
    }
    PyObject *python_value() const {
        if (!floating) return PyLong_FromLongLong(integer);
        double result = high;
        if (correction != 0 && std::isfinite(correction)) result += correction;
        return PyFloat_FromDouble(result);
    }
};
