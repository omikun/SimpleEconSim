#pragma once
#include <Python.h>

PyObject *build_trace_row(PyObject *, PyObject *const *arguments, Py_ssize_t count);
PyObject *make_trace_row_builder(PyObject *, PyObject *arguments);
