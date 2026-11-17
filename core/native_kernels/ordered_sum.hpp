#pragma once
#include <Python.h>
#include "ordered_arithmetic.hpp"

struct OrderedSum : OrderedArithmetic {
    PyObject *python_value() const {
        if (!floating) return PyLong_FromLongLong(integer);
        return PyFloat_FromDouble(value());
    }
};
