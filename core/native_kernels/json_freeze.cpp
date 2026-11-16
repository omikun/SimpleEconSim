#include "json_freeze.hpp"
#include "py_ref.hpp"
#include <cmath>

namespace {
// Exact builtins have no callbacks while traversed under the GIL. Other
// objects, cycles and deep trees use the reference before changing its budget.
PyObject *copy_tree(PyObject *value, PyObject *budget, unsigned long long &bytes, unsigned depth) {
    if (depth > 64 || value == budget) return Py_NewRef(Py_NotImplemented);
    // Container allocation can run cyclic GC and arbitrary finalizers. Own
    // each input while copying; callers may remove it from its parent in GC.
    PyRef source(Py_NewRef(value));
    if (PyUnicode_CheckExact(value)) {
        bytes += 12 * PyUnicode_GET_LENGTH(value) + 2;
        return Py_NewRef(value);
    }
    if (value == Py_None || PyBool_Check(value) || PyLong_CheckExact(value)) {
        bytes += 32;
        return Py_NewRef(value);
    }
    if (PyFloat_CheckExact(value)) {
        if (!std::isfinite(PyFloat_AS_DOUBLE(value))) return Py_NewRef(Py_NotImplemented);
        bytes += 32;
        return Py_NewRef(value);
    }
    if (PyDict_CheckExact(value)) {
        PyRef result(PyDict_New());
        if (!result) return nullptr;
        bytes += 4 * PyDict_Size(value) + 2;
        const Py_ssize_t size = PyDict_Size(value);
        Py_ssize_t position = 0;
        PyObject *key, *item;
        while (PyDict_Next(value, &position, &key, &item)) {
            if (!PyUnicode_CheckExact(key)) return Py_NewRef(Py_NotImplemented);
            PyRef owned_key(Py_NewRef(key)), owned_item(Py_NewRef(item));
            bytes += (PyUnicode_IS_ASCII(key) ? 6 : 12) * PyUnicode_GET_LENGTH(key);
            PyRef copied;
            if (PyUnicode_CheckExact(item)) {
                bytes += (PyUnicode_IS_ASCII(item) ? 6 : 12) * PyUnicode_GET_LENGTH(item) + 2;
                copied.reset(Py_NewRef(item));
            } else {
                copied.reset(copy_tree(item, budget, bytes, depth + 1));
            }
            if (!copied || copied.get() == Py_NotImplemented) return copied.release();
            if (PyDict_SetItem(result.get(), key, copied.get()) < 0) return nullptr;
            if (PyDict_Size(value) != size) {
                PyErr_SetString(PyExc_RuntimeError, "dictionary changed size during iteration");
                return nullptr;
            }
        }
        return result.release();
    }
    if (PyList_CheckExact(value) || PyTuple_CheckExact(value)) {
        const bool list = PyList_CheckExact(value);
        Py_ssize_t size = list ? PyList_GET_SIZE(value) : PyTuple_GET_SIZE(value);
        PyRef result(PyList_New(list ? 0 : size));
        if (!result) return nullptr;
        bytes += 2 * size + 2;
        for (Py_ssize_t i = 0; i < (list ? PyList_GET_SIZE(value) : size); ++i) {
            PyObject *item = list ? PyList_GET_ITEM(value, i) : PyTuple_GET_ITEM(value, i);
            PyRef owned_item(Py_NewRef(item));
            PyObject *copied = copy_tree(item, budget, bytes, depth + 1);
            if (!copied || copied == Py_NotImplemented) return copied;
            if (list) {
                PyRef owned_copy(copied);
                if (PyList_Append(result.get(), copied) < 0) return nullptr;
            } else {
                PyList_SET_ITEM(result.get(), i, copied);
            }
        }
        return result.release();
    }
    return Py_NewRef(Py_NotImplemented);
}

PyObject *freeze(PyObject *fallback, PyObject *const *args, Py_ssize_t count, PyObject *keywords) {
    if (keywords || count != 2 || !PyList_CheckExact(args[1]) ||
            PyList_GET_SIZE(args[1]) < 1 || !PyLong_CheckExact(PyList_GET_ITEM(args[1], 0)))
        return PyObject_Vectorcall(fallback, args, count, keywords);
    unsigned long long bytes = 0;
    PyRef result(copy_tree(args[0], args[1], bytes, 0));
    if (!result) return nullptr;
    if (result.get() == Py_NotImplemented) return PyObject_Vectorcall(fallback, args, count, nullptr);
    PyRef amount(PyLong_FromUnsignedLongLong(bytes));
    if (!amount) return nullptr;
    PyRef budget(PyNumber_Add(PyList_GET_ITEM(args[1], 0), amount.get()));
    if (!budget || PyList_SetItem(args[1], 0, budget.release()) < 0) return nullptr;
    return result.release();
}

PyMethodDef method = {"freeze", reinterpret_cast<PyCFunction>(freeze), METH_FASTCALL | METH_KEYWORDS,
                     "Copy ordinary evidence trees, retaining the reference for compatibility objects."};
}

PyObject *make_json_freezer(PyObject *, PyObject *fallback) {
    if (!PyCallable_Check(fallback)) {
        PyErr_SetString(PyExc_TypeError, "A Python evidence-copy reference is required");
        return nullptr;
    }
    return PyCFunction_NewEx(&method, fallback, nullptr);
}
