#define PY_SSIZE_T_CLEAN
#include "account_locations.hpp"
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace {
bool plain_sequence(PyObject *value) {
    return PyList_CheckExact(value) || PyTuple_CheckExact(value);
}
Py_ssize_t size(PyObject *value) {
    return PyList_CheckExact(value) ? PyList_GET_SIZE(value) : PyTuple_GET_SIZE(value);
}
PyObject *item(PyObject *value, Py_ssize_t index) {
    return PyList_CheckExact(value) ? PyList_GET_ITEM(value, index) : PyTuple_GET_ITEM(value, index);
}

// Only ordinary instance fields are eligible. Exotic descriptors/readers retain
// the original Python path; inspecting eligibility never executes their getters.
bool class_defines_agents(PyTypeObject *type) {
    for (Py_ssize_t i = 0; i < PyTuple_GET_SIZE(type->tp_mro); ++i) {
        auto *base = reinterpret_cast<PyTypeObject *>(PyTuple_GET_ITEM(type->tp_mro, i));
        PyObject *dict = PyType_GetDict(base);
        if (!dict) return true;
        bool found = PyDict_GetItemString(dict, "agents") != nullptr;
        Py_DECREF(dict);
        if (found) return true;
    }
    return false;
}

// Returns a new reference, or NotImplemented for an unsupported roster.
PyObject *roster(PyObject *region) {
    auto *type = Py_TYPE(region);
    if (type->tp_getattro != PyObject_GenericGetAttr || Py_TYPE(type) != &PyType_Type ||
        class_defines_agents(type))
        return Py_NewRef(Py_NotImplemented);
    PyObject *dict = PyObject_GenericGetDict(region, nullptr);
    if (!dict) {
        if (PyErr_ExceptionMatches(PyExc_AttributeError)) {
            PyErr_Clear(); return Py_NewRef(Py_NotImplemented);
        }
        return nullptr;
    }
    PyObject *agents = PyDict_GetItemString(dict, "agents");
    PyObject *result = agents ? Py_NewRef(agents) : PyTuple_New(0);
    Py_DECREF(dict);
    if (result && !plain_sequence(result)) {
        Py_DECREF(result); return Py_NewRef(Py_NotImplemented);
    }
    return result;
}

struct Locations {
    // Parallel columns: object identity -> compact owning-region row. No Python
    // dict, actor field access, equality call or roster search on the query path.
    std::vector<PyObject *> identities;
    std::vector<Py_ssize_t> region_rows;
    std::vector<PyObject *> regions;

    ~Locations() {
        for (auto *object : identities) Py_XDECREF(object);
        for (auto *region : regions) Py_DECREF(region);
    }
    size_t slot(PyObject *actor) const {
        auto key = reinterpret_cast<uintptr_t>(actor) >> 4;
        return (key * UINT64_C(11400714819323198485)) & (identities.size() - 1);
    }
    void add(PyObject *actor, Py_ssize_t region) {
        size_t position = slot(actor);
        while (identities[position] && identities[position] != actor)
            position = (position + 1) & (identities.size() - 1);
        if (!identities[position]) {
            identities[position] = Py_NewRef(actor);
            region_rows[position] = region; // First region wins, as in Python.
        }
    }
    PyObject *find(PyObject *actor) const {
        size_t position = slot(actor);
        while (identities[position]) {
            if (identities[position] == actor)
                return Py_NewRef(regions[region_rows[position]]);
            position = (position + 1) & (identities.size() - 1);
        }
        return Py_NewRef(Py_None);
    }
};

struct AccountLocations {
    PyObject_HEAD
    Locations *columns;
};
int traverse(AccountLocations *self, visitproc visit, void *arg) {
    if (self->columns) {
        for (auto *object : self->columns->identities) Py_VISIT(object);
        for (auto *region : self->columns->regions) Py_VISIT(region);
    }
    return 0;
}
int clear(AccountLocations *self) {
    delete self->columns; self->columns = nullptr; return 0;
}
void dealloc(AccountLocations *self) {
    PyObject_GC_UnTrack(self); clear(self);
    Py_TYPE(self)->tp_free(reinterpret_cast<PyObject *>(self));
}
PyObject *find(AccountLocations *self, PyObject *actor) {
    if (!self->columns) {
        PyErr_SetString(PyExc_RuntimeError, "Account locations have been cleared"); return nullptr;
    }
    return self->columns->find(actor);
}
PyMethodDef index_methods[] = {
    {"find", reinterpret_cast<PyCFunction>(find), METH_O, "Resolve an exact object identity."},
    {nullptr, nullptr, 0, nullptr}
};
PyTypeObject index_type = {PyVarObject_HEAD_INIT(nullptr, 0)};
} // namespace

int ready_account_locations() {
    index_type.tp_name = "_native_kernels.AccountLocations";
    index_type.tp_basicsize = sizeof(AccountLocations);
    index_type.tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC;
    index_type.tp_traverse = reinterpret_cast<traverseproc>(traverse);
    index_type.tp_clear = reinterpret_cast<inquiry>(clear);
    index_type.tp_dealloc = reinterpret_cast<destructor>(dealloc);
    index_type.tp_methods = index_methods;
    return PyType_Ready(&index_type);
}

PyObject *build_account_locations(PyObject *, PyObject *regions) {
    if (!plain_sequence(regions)) return Py_NewRef(Py_None);
    std::vector<PyObject *> rosters;
    size_t count = 0;
    AccountLocations *self = nullptr;
    try {
        rosters.reserve(size(regions));
        for (Py_ssize_t i = 0; i < size(regions); ++i) {
            PyObject *agents = roster(item(regions, i));
            if (!agents || agents == Py_NotImplemented) {
                Py_XDECREF(agents);
                for (auto *r : rosters) Py_DECREF(r);
                return PyErr_Occurred() ? nullptr : Py_NewRef(Py_None);
            }
            rosters.push_back(agents);
            if (count > (std::numeric_limits<size_t>::max() / 2) - size(agents))
                throw std::bad_alloc();
            count += size(agents);
        }
        self = PyObject_GC_New(AccountLocations, &index_type);
        if (!self) { for (auto *r : rosters) Py_DECREF(r); return nullptr; }
        self->columns = nullptr;
        self->columns = new Locations;
        size_t capacity = 2;
        while (capacity < count * 2) {
            if (capacity > std::numeric_limits<size_t>::max() / 2) throw std::bad_alloc();
            capacity *= 2;
        }
        self->columns->identities.resize(capacity, nullptr);
        self->columns->region_rows.resize(capacity);
        self->columns->regions.reserve(size(regions));
        for (Py_ssize_t i = 0; i < size(regions); ++i) {
            self->columns->regions.push_back(Py_NewRef(item(regions, i)));
            for (Py_ssize_t j = 0; j < size(rosters[i]); ++j)
                self->columns->add(item(rosters[i], j), i);
        }
        for (auto *r : rosters) Py_DECREF(r);
        PyObject_GC_Track(self);
        return reinterpret_cast<PyObject *>(self);
    } catch (const std::bad_alloc &) {
        for (auto *r : rosters) Py_DECREF(r);
        Py_XDECREF(self); return PyErr_NoMemory();
    }
}

PyObject *find_account_region(PyObject *, PyObject *arguments) {
    PyObject *regions, *actor;
    if (!PyArg_ParseTuple(arguments, "OO", &regions, &actor)) return nullptr;
    if (!plain_sequence(regions)) return Py_NewRef(Py_NotImplemented);
    for (Py_ssize_t i = 0; i < size(regions); ++i) {
        PyObject *region = item(regions, i);
        PyObject *agents = roster(region);
        if (!agents || agents == Py_NotImplemented) return agents;
        bool found = false;
        for (Py_ssize_t j = 0; j < size(agents); ++j) {
            if (item(agents, j) == actor) { found = true; break; }
        }
        Py_DECREF(agents);
        if (found) return Py_NewRef(region);
    }
    return Py_NewRef(Py_None);
}
