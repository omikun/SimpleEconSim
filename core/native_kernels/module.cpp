// Batched native kernels. No gameplay policy or mutable-world ownership here.
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include "account_locations.hpp"
#include "account_columns.hpp"
#include "trace_rows.hpp"
#include "farm_work.hpp"
#include "json_freeze.hpp"
#include "career_columns.hpp"

static PyMethodDef methods[] = {
    {"career_proposal_stats", career_proposal_stats, METH_NOARGS,
     "Report native frame usage outside saved economic state."},
    {"career_proposals", career_proposals, METH_VARARGS,
     "Compare a regional career frame through native columns and stable candidate ranking."},
    {"make_json_freezer", make_json_freezer, METH_O,
     "Bind an exact-builtin evidence copier and its Python reference."},
    {"index_farm_work", index_farm_work, METH_VARARGS,
     "Group sparse work into farm-major columns, preserving contributor order."},
    {"make_trace_row_builder", make_trace_row_builder, METH_VARARGS,
     "Bind immutable record keys and the Python reference once at import."},
    {"build_trace_row", reinterpret_cast<PyCFunction>(build_trace_row), METH_FASTCALL,
     "Construct a complete causal record without changing inputs or indexes."},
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
