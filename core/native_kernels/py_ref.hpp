#pragma once
#include <Python.h>
#include <memory>

struct DecRef {
    void operator()(PyObject *value) const { Py_XDECREF(value); }
};
using PyRef = std::unique_ptr<PyObject, DecRef>;
