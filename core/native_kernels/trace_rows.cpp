#include "trace_rows.hpp"
#include "py_ref.hpp"

namespace {
PyObject *clock_value(PyObject *clock, PyObject *name, PyObject *fallback) {
    PyObject *value = PyDict_GetItemWithError(clock, name);
    return value ? value : fallback;
}
bool same_text(PyObject *value, const char *text) {
    return PyUnicode_CompareWithASCIIString(value, text) == 0;
}
} // namespace

// Input fields already exist at the Python recording boundary. Construct only
// the output dictionary here: no policy evaluation, clocks, provenance indexes,
// JSON encoding, I/O or mutable game state are owned by this kernel.
PyObject *build_trace_row(PyObject *prototype, PyObject *const *a, Py_ssize_t count) {
    if (count != 19) {
        PyErr_SetString(PyExc_TypeError, "build_trace_row expects 19 arguments"); return nullptr;
    }
    PyObject *keys = a[0], *clock = a[5], *extra = a[18];
    if (!PyTuple_CheckExact(keys) || PyTuple_GET_SIZE(keys) != 23 ||
            !PyDict_CheckExact(clock) || !PyDict_CheckExact(extra) ||
            !PyUnicode_CheckExact(a[2]) || !PyUnicode_CheckExact(a[3]) ||
            !PyLong_CheckExact(a[4]) || !PyUnicode_CheckExact(a[8]) ||
            (a[6] != Py_None && !PyUnicode_CheckExact(a[6])))
        return Py_NewRef(Py_NotImplemented);
    int truth = PyObject_IsTrue(a[6]);
    if (truth < 0) return nullptr;
    bool main = same_text(a[3], "main");
    PyRef identity(main ? PyUnicode_FromFormat("%U:%S", a[2], a[4])
                        : PyUnicode_FromFormat("%U:%U:%S", a[2], a[3], a[4]));
    // Preserve CPython's compact Unicode-key layout. Generic presizing creates
    // a substantially larger general-key table even though every key is text.
    PyRef zero(PyLong_FromLong(0));
    PyRef row(prototype && PyDict_CheckExact(prototype) ? PyDict_Copy(prototype) : PyDict_New());
    if (!identity || !zero || !row) return nullptr;
    PyObject *unknown = PyTuple_GET_ITEM(keys, 22);
    bool exact = same_text(a[8], "calculation") || same_text(a[8], "transfer") || same_text(a[8], "outcome");
    PyObject *values[] = {a[1], a[2], a[3], identity.get(), a[4],
        clock_value(clock, PyTuple_GET_ITEM(keys, 5), zero.get()),
        clock_value(clock, PyTuple_GET_ITEM(keys, 6), zero.get()),
        truth ? a[6] : clock_value(clock, PyTuple_GET_ITEM(keys, 7), unknown), a[7], a[8],
        PyTuple_GET_ITEM(keys, exact ? 21 : 22)};
    if (PyErr_Occurred()) return nullptr;
    for (int i = 0; i < 11; ++i)
        if (PyDict_SetItem(row.get(), PyTuple_GET_ITEM(keys, i), values[i]) < 0) return nullptr;
    // Keep insertion order and even subclass subtraction behavior identical.
    for (int i = 9; i <= 12; ++i)
        if (a[i] != Py_None && PyDict_SetItem(row.get(), PyTuple_GET_ITEM(keys, i + 2), a[i]) < 0)
            return nullptr;
    if ((PyLong_Check(a[11]) || PyFloat_Check(a[11])) &&
            (PyLong_Check(a[12]) || PyFloat_Check(a[12]))) {
        PyRef delta(PyNumber_Subtract(a[12], a[11]));
        if (!delta || PyDict_SetItem(row.get(), PyTuple_GET_ITEM(keys, 15), delta.get()) < 0) return nullptr;
    }
    for (int i = 13; i <= 17; ++i)
        if (a[i] != Py_None && PyDict_SetItem(row.get(), PyTuple_GET_ITEM(keys, i + 3), a[i]) < 0)
            return nullptr;
    if (PyDict_Update(row.get(), extra) < 0) return nullptr;
    return row.release();
}

namespace {
PyObject *bound_builder(PyObject *state, PyObject *const *arguments, Py_ssize_t count, PyObject *keywords) {
    PyObject *fallback = PyTuple_GET_ITEM(state, 1);
    if (count != 18 || keywords != nullptr) return PyObject_Vectorcall(fallback, arguments, count, keywords);
    PyObject *all[19] = {PyTuple_GET_ITEM(state, 0)};
    for (int i = 0; i < 18; ++i) all[i + 1] = arguments[i];
    PyObject *row = build_trace_row(PyTuple_GET_ITEM(state, 2), all, 19);
    if (row != Py_NotImplemented) return row;
    Py_DECREF(row);
    return PyObject_Vectorcall(fallback, arguments, count, nullptr);
}
PyMethodDef builder_method = {"build_row", reinterpret_cast<PyCFunction>(bound_builder),
                             METH_FASTCALL | METH_KEYWORDS, "Build a causal record or use its exact Python reference."};
} // namespace

PyObject *make_trace_row_builder(PyObject *, PyObject *arguments) {
    PyObject *keys, *fallback;
    if (!PyArg_ParseTuple(arguments, "OO", &keys, &fallback)) return nullptr;
    if (!PyTuple_CheckExact(keys) || PyTuple_GET_SIZE(keys) != 23 || !PyCallable_Check(fallback)) {
        PyErr_SetString(PyExc_TypeError, "Expected record keys and a reference builder"); return nullptr;
    }
    PyRef prototype(PyDict_New());
    if (!prototype) return nullptr;
    for (int i = 0; i < 11; ++i)
        if (PyDict_SetItem(prototype.get(), PyTuple_GET_ITEM(keys, i), Py_None) < 0) return nullptr;
    PyRef state(PyTuple_Pack(3, keys, fallback, prototype.get()));
    return state ? PyCFunction_NewEx(&builder_method, state.get(), nullptr) : nullptr;
}
