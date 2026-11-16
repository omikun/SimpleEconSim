#include "account_columns.hpp"
#include "ordered_sum.hpp"
#include <memory>
#include <new>

namespace {
void dispose_rules(PyObject *capsule) {
    delete static_cast<AccountRules *>(PyCapsule_GetPointer(capsule, "_native_kernels.AccountRules"));
}
} // namespace

PyObject *compile_account_rules(PyObject *, PyObject *schema) {
    if (!PyTuple_CheckExact(schema)) {
        PyErr_SetString(PyExc_TypeError, "Account rules must be a tuple"); return nullptr;
    }
    try {
        auto result = std::make_unique<AccountRules>();
        result->kind_codes = PyDict_New();
        if (!result->kind_codes) return nullptr;
        for (Py_ssize_t i = 0; i < PyTuple_GET_SIZE(schema); ++i) {
            int stream, party, value;
            PyObject *kinds;
            if (!PyArg_ParseTuple(PyTuple_GET_ITEM(schema, i), "iiOi", &stream, &party, &kinds, &value)) return nullptr;
            if (stream < 0 || stream > 1 || party < 0 || party > 1 || value < 0 || value > 4 || !PyTuple_CheckExact(kinds)) {
                PyErr_SetString(PyExc_ValueError, "Invalid account rule"); return nullptr;
            }
            uint64_t mask = 0;
            for (Py_ssize_t j = 0; j < PyTuple_GET_SIZE(kinds); ++j) {
                PyObject *name = PyTuple_GET_ITEM(kinds, j);
                if (!PyUnicode_CheckExact(name)) { PyErr_SetString(PyExc_TypeError, "Kind must be text"); return nullptr; }
                PyObject *code = PyDict_GetItemWithError(result->kind_codes, name);
                unsigned index;
                if (code) index = static_cast<unsigned>(PyLong_AsLong(code));
                else {
                    index = result->values_needed.size();
                    if (index >= 64) { PyErr_SetString(PyExc_ValueError, "Too many account kinds"); return nullptr; }
                    code = PyLong_FromUnsignedLong(index);
                    if (!code) return nullptr;
                    int status = PyDict_SetItem(result->kind_codes, name, code);
                    Py_DECREF(code);
                    if (status < 0) return nullptr;
                    result->values_needed.push_back(0);
                }
                result->values_needed[index] |= 1U << value;
                mask |= UINT64_C(1) << index;
            }
            result->fields.push_back({stream, party, value, mask});
        }
        PyObject *capsule = PyCapsule_New(result.get(), "_native_kernels.AccountRules", dispose_rules);
        if (capsule) result.release();
        return capsule;
    } catch (const std::bad_alloc &) { return PyErr_NoMemory(); }
}

PyObject *account_totals(PyObject *, PyObject *arguments) {
    PyObject *capsule, *ids, *local, *cash;
    if (!PyArg_ParseTuple(arguments, "OOOO", &capsule, &ids, &local, &cash)) return nullptr;
    auto *rules = static_cast<AccountRules *>(PyCapsule_GetPointer(capsule, "_native_kernels.AccountRules"));
    if (!rules) return nullptr;
    if (!PyList_CheckExact(ids)) return Py_NewRef(Py_None);
    try {
        Py_ssize_t actors = PyList_GET_SIZE(ids);
        std::vector<int> rows;
        for (Py_ssize_t i = 0; i < actors; ++i) {
            PyObject *value = PyList_GET_ITEM(ids, i);
            if (!PyLong_CheckExact(value)) return Py_NewRef(Py_None);
            int overflow = 0;
            long id = PyLong_AsLongAndOverflow(value, &overflow);
            if (overflow || id < 0 || id > 1000000) return Py_NewRef(Py_None);
            if (static_cast<size_t>(id) >= rows.size()) rows.resize(id + 1, -1);
            if (rows[id] != -1) return Py_NewRef(Py_None);
            rows[id] = static_cast<int>(i);
        }
        std::array<AccountColumns, 2> events;
        if (!pack_account_events(local, *rules, rows, events[0]) ||
            !pack_account_events(cash, *rules, rows, events[1]))
            return PyErr_Occurred() ? nullptr : Py_NewRef(Py_None);
        // Field-major output columns and sequential event columns: all Python
        // dict interpretation is finished before the cache-friendly hot loops.
        std::vector<std::vector<OrderedSum>> columns(rules->fields.size(), std::vector<OrderedSum>(actors));
        Py_BEGIN_ALLOW_THREADS
        for (size_t f = 0; f < rules->fields.size(); ++f) {
            const auto &rule = rules->fields[f];
            const auto &event = events[rule.stream];
            const auto &party = rule.recipient ? event.recipient : event.payer;
            for (size_t i = 0; i < event.kinds.size(); ++i) {
                int row = party[i];
                if (row >= 0 && (event.kinds[i] & rule.kinds))
                    columns[f][row].add(event.values[rule.value][i], event.floating[rule.value][i]);
            }
        }
        Py_END_ALLOW_THREADS
        PyObject *result = PyList_New(actors);
        if (!result) return nullptr;
        for (Py_ssize_t row = 0; row < actors; ++row) {
            PyObject *values = PyTuple_New(rules->fields.size());
            if (!values) { Py_DECREF(result); return nullptr; }
            PyList_SET_ITEM(result, row, values);
            for (size_t f = 0; f < rules->fields.size(); ++f) {
                PyObject *value = columns[f][row].python_value();
                if (!value) { Py_DECREF(result); return nullptr; }
                PyTuple_SET_ITEM(values, f, value);
            }
        }
        return result;
    } catch (const std::bad_alloc &) { return PyErr_NoMemory(); }
}
