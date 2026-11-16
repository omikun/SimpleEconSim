// Batched native kernels. No gameplay policy or mutable-world ownership here.
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include "account_locations.hpp"
#include "account_columns.hpp"

static PyMethodDef methods[] = {
    {"compile_account_rules", compile_account_rules, METH_O, "Compile shared reduction policy into integer masks."},
    {"account_totals", account_totals, METH_VARARGS, "Reduce account streams through native structure-of-arrays columns."},
    {"account_locations", build_account_locations, METH_O,
     "Snapshot plain regional rosters into an identity-indexed structure of arrays."},
    {"find_account_region", find_account_region, METH_VARARGS,
     "Search current plain rosters without Python generator or dictionary loops."},
    {nullptr, nullptr, 0, nullptr}
};
static PyModuleDef definition = {
    PyModuleDef_HEAD_INIT, "_native_kernels", "Indexed C++ simulation kernels.", -1, methods
};

PyMODINIT_FUNC PyInit__native_kernels() {
    if (ready_account_locations() < 0) return nullptr;
    PyObject *module = PyModule_Create(&definition);
    if (module && PyModule_AddStringConstant(module, "SOURCE_SHA256", COC_KERNEL_SOURCE_SHA) < 0)
        Py_CLEAR(module);
    return module;
}
