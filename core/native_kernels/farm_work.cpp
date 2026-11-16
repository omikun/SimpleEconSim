#include "farm_work.hpp"
#include "numeric_input.hpp"
#include "ordered_sum.hpp"
#include "py_ref.hpp"
#include <vector>

// Convert sparse person->activity rows to farm-major columns once. Missing
// activity cells are integer zero, so they need neither storage nor lookups.
// Contributions keep the source person order within every farm reduction.
PyObject *index_farm_work(PyObject *, PyObject *arguments) {
    PyObject *names, *work_rows, *people;
    if (!PyArg_ParseTuple(arguments, "OOO", &names, &work_rows, &people)) return nullptr;
    if (!PyTuple_CheckExact(names) || !PyDict_CheckExact(work_rows) || !PyDict_CheckExact(people))
        return Py_NewRef(Py_None);
    try {
        Py_ssize_t farms = PyTuple_GET_SIZE(names);
        if (farms > 1000000 || PyDict_Size(work_rows) > 1000000) return Py_NewRef(Py_None);
        PyRef lookup(PyDict_New()), activities_key(PyUnicode_InternFromString("activities"));
        if (!lookup || !activities_key) return nullptr;
        for (Py_ssize_t i = 0; i < farms; ++i) {
            PyObject *name = PyTuple_GET_ITEM(names, i);
            if (!PyUnicode_CheckExact(name)) return Py_NewRef(Py_None);
            int duplicate = PyDict_Contains(lookup.get(), name);
            if (duplicate < 0) return nullptr;
            if (duplicate) return Py_NewRef(Py_None);
            PyRef row(PyLong_FromSsize_t(i));
            if (!row || PyDict_SetItem(lookup.get(), name, row.get()) < 0) return nullptr;
        }
        std::vector<Py_ssize_t> farm_rows, counts(farms, 0);
        std::vector<PyObject *> persons, work_objects;
        std::vector<double> work;
        std::vector<uint8_t> floating;
        PyObject *person_id, *record;
        Py_ssize_t position = 0;
        while (PyDict_Next(work_rows, &position, &person_id, &record)) {
            if (!PyLong_CheckExact(person_id) || !PyDict_CheckExact(record)) return Py_NewRef(Py_None);
            PyObject *activities = PyDict_GetItemWithError(record, activities_key.get());
            if (PyErr_Occurred()) return nullptr;
            if (!activities) continue;
            if (!PyDict_CheckExact(activities)) return Py_NewRef(Py_None);
            PyObject *name, *value;
            Py_ssize_t activity_position = 0;
            while (PyDict_Next(activities, &activity_position, &name, &value)) {
                if (!PyUnicode_CheckExact(name)) return Py_NewRef(Py_None);
                PyObject *row_object = PyDict_GetItemWithError(lookup.get(), name);
                if (PyErr_Occurred()) return nullptr;
                if (!row_object) continue;
                double amount; uint8_t is_float;
                if (!bounded_number(value, amount, is_float) || amount < 0) return Py_NewRef(Py_None);
                Py_ssize_t row = PyLong_AsSsize_t(row_object);
                PyObject *person = PyDict_GetItemWithError(people, person_id);
                if (PyErr_Occurred()) return nullptr;
                farm_rows.push_back(row); persons.push_back(person); work_objects.push_back(value);
                work.push_back(amount); floating.push_back(is_float); ++counts[row];
            }
        }
        // Stable CSR scatter: contiguous positions per farm, parallel work and
        // person columns. No activity dictionaries in the per-farm hot loops.
        std::vector<Py_ssize_t> offsets(farms + 1, 0), cursor(farms), indices(work.size());
        for (Py_ssize_t f = 0; f < farms; ++f) offsets[f + 1] = offsets[f] + counts[f];
        cursor.assign(offsets.begin(), offsets.end() - 1);
        for (size_t i = 0; i < farm_rows.size(); ++i) indices[cursor[farm_rows[i]]++] = i;
        PyRef result(PyTuple_New(farms));
        if (!result) return nullptr;
        for (Py_ssize_t f = 0; f < farms; ++f) {
            OrderedSum supplied;
            PyRef workers(PyList_New(0));
            if (!workers) return nullptr;
            for (Py_ssize_t j = offsets[f]; j < offsets[f + 1]; ++j) {
                Py_ssize_t i = indices[j];
                supplied.add(work[i], floating[i]);
                if (persons[i]) {
                    PyRef pair(PyTuple_Pack(2, persons[i], work_objects[i]));
                    if (!pair || PyList_Append(workers.get(), pair.get()) < 0) return nullptr;
                }
            }
            PyRef total(supplied.python_value()), frozen_workers(PyList_AsTuple(workers.get()));
            if (!total || !frozen_workers) return nullptr;
            PyObject *row = PyTuple_Pack(2, total.get(), frozen_workers.get());
            if (!row) return nullptr;
            PyTuple_SET_ITEM(result.get(), f, row);
        }
        return result.release();
    } catch (const std::bad_alloc &) { return PyErr_NoMemory(); }
}
