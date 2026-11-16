#pragma once
#include <Python.h>

PyObject *build_account_locations(PyObject *, PyObject *regions);
PyObject *find_account_region(PyObject *, PyObject *arguments);
int ready_account_locations();
