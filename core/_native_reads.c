/* Optional CPython read kernels. Economic rules and scope lifetimes stay in Python. */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <stddef.h>
#include <structmember.h>
#ifndef COC_NATIVE_SOURCE_SHA
#define COC_NATIVE_SOURCE_SHA "unverified"
#endif

static PyObject *food_positions, *food_scale, *python_inventory_item;
static PyObject *python_agent_getattr, *python_agent_setattr, *python_inv_get, *goods_type;
static PyObject *extra_name, *bids_name, *inventory_name;
static PyObject *slot_type, *object_getattribute;
static unsigned int slot_version;
static Py_ssize_t slot_offsets[3] = {-1, -1, -1};

static PyObject *raw_attribute(PyTypeObject *type, PyObject *name) {
    PyObject *mro = type->tp_mro;
    for (Py_ssize_t i = 0; i < PyTuple_GET_SIZE(mro); i++) {
        PyTypeObject *base = (PyTypeObject *)PyTuple_GET_ITEM(mro, i);
#if PY_VERSION_HEX >= 0x030C0000
        PyObject *dictionary = PyType_GetDict(base);
#else
        PyObject *dictionary = Py_XNewRef(base->tp_dict);
#endif
        if (dictionary == NULL) return NULL;
        PyObject *value = PyDict_GetItemWithError(dictionary, name);
        Py_DECREF(dictionary);  /* The class retains the namespace and value. */
        if (value != NULL || PyErr_Occurred()) return value;
    }
    return NULL;
}

static PyObject *slot_attribute(PyObject *self, PyObject *name, int field, int optional) {
    PyTypeObject *type = Py_TYPE(self);
    if ((PyObject *)type == slot_type && slot_version != 0 && slot_version == type->tp_version_tag
        && slot_offsets[field] >= 0) {
        PyObject *value = *(PyObject **)((char *)self + slot_offsets[field]);
        if (value != NULL) return Py_NewRef(value);
        if (optional) return Py_NewRef(Py_None);
    }
    PyObject *value = optional ? PyObject_GenericGetAttr(self, name) : PyObject_GetAttr(self, name);
    if (optional && value == NULL && PyErr_ExceptionMatches(PyExc_AttributeError)) {
        PyErr_Clear(); value = Py_NewRef(Py_None);
    }
    if (value == NULL || Py_TYPE(type) != &PyType_Type) return value;
    /* Cache the class layout, never an actor's value. Type mutation resets its
       version tag. Custom __getattribute__ retains ordinary dynamic lookup. */
    PyObject *names[] = {inventory_name, extra_name, bids_name};
    Py_ssize_t offsets[3] = {-1, -1, -1};
    PyObject *getattribute_name = PyUnicode_InternFromString("__getattribute__");
    if (getattribute_name == NULL) { Py_DECREF(value); return NULL; }
    PyObject *getattribute = raw_attribute(type, getattribute_name);
    Py_DECREF(getattribute_name);
    for (int i = 0; i < 3; i++) {
        PyObject *descriptor = raw_attribute(type, names[i]);
        if (descriptor != NULL && Py_IS_TYPE(descriptor, &PyMemberDescr_Type)) {
            PyMemberDescrObject *member = (PyMemberDescrObject *)descriptor;
            if ((i != 0 || getattribute == object_getattribute) &&
                PyType_IsSubtype(type, PyDescr_TYPE(descriptor)) &&
                member->d_member->type == T_OBJECT_EX && member->d_member->offset >= 0 &&
                member->d_member->offset + (Py_ssize_t)sizeof(PyObject *) <= type->tp_basicsize)
                offsets[i] = member->d_member->offset;
        }
    }
    if (PyErr_Occurred()) { Py_DECREF(value); return NULL; }
    PyObject *previous = slot_type;
    slot_type = Py_NewRef((PyObject *)type);
    for (int i = 0; i < 3; i++) slot_offsets[i] = offsets[i];
    slot_version = type->tp_version_tag;
    Py_XDECREF(previous);
    return value;
}

static int order_field(PyObject *name) {
    if (PyUnicode_GET_LENGTH(name) < 4 || PyUnicode_READ_CHAR(name, 3) != '_') return 0;
    return ((PyUnicode_READ_CHAR(name, 0) == 'b' && PyUnicode_READ_CHAR(name, 1) == 'i' &&
             PyUnicode_READ_CHAR(name, 2) == 'd') ||
            (PyUnicode_READ_CHAR(name, 0) == 'a' && PyUnicode_READ_CHAR(name, 1) == 's' &&
             PyUnicode_READ_CHAR(name, 2) == 'k'));
}

static PyObject *optional_attribute(PyObject *self, PyObject *name) {
    return slot_attribute(self, name, name == extra_name ? 1 : 2, 1);
}

static PyObject *agent_getattr(PyObject *self, PyObject *name) {
    if (!PyUnicode_CheckExact(name))
        return PyObject_CallFunctionObjArgs(python_agent_getattr, self, name, NULL);
    int order = order_field(name);
    PyObject *mapping = optional_attribute(self, order ? bids_name : extra_name);
    if (mapping == NULL) return NULL;
    int present = PyObject_IsTrue(mapping);
    if (present > 0) present = PySequence_Contains(mapping, name);
    if (present > 0) {
        PyObject *result = PyObject_GetItem(mapping, name);
        Py_DECREF(mapping); return result;
    }
    Py_DECREF(mapping);
    if (present < 0) return NULL;
    if (order) return PyFloat_FromDouble(0.0);
    PyObject *type_name = PyObject_GetAttrString((PyObject *)Py_TYPE(self), "__name__");
    if (type_name != NULL) {
        PyErr_Format(PyExc_AttributeError, "'%U' object has no attribute '%U'", type_name, name);
        Py_DECREF(type_name);
    }
    return NULL;
}

static PyObject *agent_setattr(PyObject *self, PyObject *arguments) {
    PyObject *name, *value;
    if (!PyArg_ParseTuple(arguments, "OO", &name, &value)) return NULL;
    if (!PyUnicode_CheckExact(name) ||
        PyUnicode_CompareWithASCIIString(name, "inventory") == 0 ||
        PyUnicode_CompareWithASCIIString(name, "inventory_export") == 0 ||
        PyUnicode_CompareWithASCIIString(name, "inventory_foreign") == 0)
        return PyObject_CallFunctionObjArgs(python_agent_setattr, self, name, value, NULL);
    if (PyObject_GenericSetAttr(self, name, value) == 0) Py_RETURN_NONE;
    if (!PyErr_ExceptionMatches(PyExc_AttributeError)) return NULL;
    PyErr_Clear();
    PyObject *field = order_field(name) ? bids_name : extra_name;
    PyObject *mapping = optional_attribute(self, field);
    if (mapping == NULL) return NULL;
    if (mapping == Py_None) {
        Py_SETREF(mapping, PyDict_New());
        if (mapping == NULL) return NULL;
        if (PyObject_GenericSetAttr(self, field, mapping) < 0) { Py_DECREF(mapping); return NULL; }
    }
    int result = PyObject_SetItem(mapping, name, value);
    Py_DECREF(mapping);
    if (result < 0) return NULL;
    Py_RETURN_NONE;
}

static PyObject *call_original(PyObject *function, PyObject *self, PyObject *const *args,
                               Py_ssize_t count, PyObject *keywords) {
    Py_ssize_t keyword_count = keywords == NULL ? 0 : PyTuple_GET_SIZE(keywords);
    PyObject **all = PyMem_Malloc((count + keyword_count + 1) * sizeof(PyObject *));
    if (all == NULL) return PyErr_NoMemory();
    all[0] = self;
    for (Py_ssize_t i = 0; i < count + keyword_count; i++) all[i + 1] = args[i];
    PyObject *result = PyObject_Vectorcall(function, all, count + 1, keywords);
    PyMem_Free(all);
    return result;
}

static PyObject *inv_get(PyObject *self, PyObject *const *args, Py_ssize_t count, PyObject *keywords) {
    if (keywords != NULL || count < 1 || count > 2 || (PyObject *)Py_TYPE(args[0]) != goods_type)
        return call_original(python_inv_get, self, args, count, keywords);
    PyObject *inventory = slot_attribute(self, inventory_name, 0, 0);
    if (inventory == NULL) return NULL;
    PyObject *value = PyObject_GetItem(inventory, args[0]);
    Py_DECREF(inventory);
    if (value == NULL) return NULL;
    int truth = PyObject_IsTrue(value);
    if (truth > 0) return value;
    Py_DECREF(value);
    if (truth < 0) return NULL;
    return count == 2 ? Py_NewRef(args[1]) : PyLong_FromLong(0);
}

static PyMethodDef agent_methods[] = {
    {"__getattr__", agent_getattr, METH_O, "Read extension attributes and named market quotes."},
    {"__setattr__", agent_setattr, METH_VARARGS, "Write slots and extension attributes."},
    {"inv_get", (PyCFunction)inv_get, METH_FASTCALL | METH_KEYWORDS, "Read inventory with the original fallback contract."}
};

static PyObject *install_agent(PyObject *module, PyObject *arguments) {
    PyObject *type, *goods;
    if (!PyArg_ParseTuple(arguments, "OO", &type, &goods)) return NULL;
    if (!PyType_Check(type)) { PyErr_SetString(PyExc_TypeError, "Agent must be a type"); return NULL; }
    PyObject **originals[] = {&python_agent_getattr, &python_agent_setattr, &python_inv_get};
    const char *backups[] = {"__python_getattr__", "__python_setattr__", "__python_inv_get__"};
    for (int i = 0; i < 3; i++) {
        PyObject *original = PyDict_GetItemString(((PyTypeObject *)type)->tp_dict, backups[i]);
        original = original != NULL ? Py_NewRef(original) : PyObject_GetAttrString(type, agent_methods[i].ml_name);
        PyObject *descriptor = PyDescr_NewMethod((PyTypeObject *)type, &agent_methods[i]);
        if (original == NULL || descriptor == NULL) { Py_XDECREF(original); Py_XDECREF(descriptor); return NULL; }
        if (PyObject_SetAttrString(type, backups[i], original) < 0 ||
            PyObject_SetAttrString(type, agent_methods[i].ml_name, descriptor) < 0) {
            Py_DECREF(original); Py_DECREF(descriptor); return NULL;
        }
        Py_DECREF(descriptor);
        Py_XSETREF(*originals[i], original);
    }
    Py_XSETREF(goods_type, Py_NewRef(goods));
    Py_XSETREF(extra_name, PyUnicode_InternFromString("_extra_attrs"));
    Py_XSETREF(bids_name, PyUnicode_InternFromString("_custom_bids"));
    Py_XSETREF(inventory_name, PyUnicode_InternFromString("inventory"));
    Py_XSETREF(object_getattribute, PyObject_GetAttrString((PyObject *)&PyBaseObject_Type, "__getattribute__"));
    slot_version = 0;
    if (extra_name == NULL || bids_name == NULL || inventory_name == NULL || object_getattribute == NULL) return NULL;
    Py_RETURN_NONE;
}

typedef struct {
    PyObject_HEAD
    vectorcallfunc vectorcall;
    PyObject *variable, *function, *dictionary, *cache_name;
    unsigned long long calls, hits, evaluations;
} ObservationReader;

static PyObject *reader_call(PyObject *object, PyObject *const *arguments,
                             size_t count_flags, PyObject *keywords) {
    ObservationReader *self = (ObservationReader *)object;
    PyObject *window = NULL, *cache = NULL, *args = NULL, *fields = NULL;
    PyObject *key = NULL, *value = NULL;
    if (self->variable == NULL || self->function == NULL || self->cache_name == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "Observation reader has been cleared"); return NULL;
    }
    self->calls++;
    if (PyContextVar_Get(self->variable, Py_None, &window) < 0) return NULL;
    if (window == Py_None) goto uncached;
    cache = PyObject_GetAttr(window, self->cache_name);
    if (cache == NULL) goto done;
    if (cache == Py_None) goto uncached;
    Py_ssize_t count = PyVectorcall_NARGS(count_flags);
    Py_ssize_t keyword_count = keywords == NULL ? 0 : PyTuple_GET_SIZE(keywords);
    args = PyTuple_New(count);
    if (args == NULL) goto done;
    for (Py_ssize_t i = 0; i < count; i++) PyTuple_SET_ITEM(args, i, Py_NewRef(arguments[i]));
    fields = PyTuple_New(keyword_count);
    if (fields == NULL) goto done;
    for (Py_ssize_t i = 0; i < keyword_count; i++) {
        PyObject *pair = PyTuple_Pack(2, PyTuple_GET_ITEM(keywords, i), arguments[count + i]);
        if (pair == NULL) goto done;
        PyTuple_SET_ITEM(fields, i, pair);
    }
    key = PyTuple_Pack(3, self->function, args, fields);
    if (key == NULL) goto done;
    value = PyDict_GetItemWithError(cache, key);
    if (value != NULL) { self->hits++; Py_INCREF(value); goto done; }
    if (PyErr_Occurred()) {
        if (!PyErr_ExceptionMatches(PyExc_TypeError)) goto done;
        PyErr_Clear(); goto uncached;
    }
    self->evaluations++;
    value = PyObject_Vectorcall(self->function, arguments, count_flags, keywords);
    if (value != NULL && PyDict_SetItem(cache, key, value) < 0) Py_CLEAR(value);
    goto done;
uncached:
    self->evaluations++;
    value = PyObject_Vectorcall(self->function, arguments, count_flags, keywords);
done:
    Py_XDECREF(window); Py_XDECREF(cache); Py_XDECREF(args);
    Py_XDECREF(fields); Py_XDECREF(key);
    return value;
}

static int reader_traverse(ObservationReader *self, visitproc visit, void *arg) {
    Py_VISIT(self->variable); Py_VISIT(self->function); Py_VISIT(self->dictionary); Py_VISIT(self->cache_name);
    return 0;
}
static int reader_clear(ObservationReader *self) {
    Py_CLEAR(self->variable); Py_CLEAR(self->function); Py_CLEAR(self->dictionary); Py_CLEAR(self->cache_name);
    return 0;
}
static void reader_dealloc(ObservationReader *self) {
    PyObject_GC_UnTrack(self);
    reader_clear(self);
    Py_TYPE(self)->tp_free((PyObject *)self);
}
static PyObject *reader_bind(PyObject *self, PyObject *instance, PyObject *type) {
    return instance == NULL || instance == Py_None ? Py_NewRef(self) : PyMethod_New(self, instance);
}
static PyObject *reader_reduce(PyObject *self, PyObject *unused) {
    return PyObject_GetAttrString(self, "__qualname__");
}
static PyObject *reader_stats(ObservationReader *self, PyObject *unused) {
    return Py_BuildValue("{sK,sK,sK}", "calls", self->calls, "hits", self->hits,
                         "evaluations", self->evaluations);
}
static PyMethodDef reader_methods[] = {
    {"cache_stats", (PyCFunction)reader_stats, METH_NOARGS, "Report scoped cache calls, hits and evaluations."},
    {"__reduce__", reader_reduce, METH_NOARGS, "Resolve the public wrapped function when pickled."},
    {NULL, NULL, 0, NULL}
};
static PyGetSetDef reader_properties[] = {
    {"__dict__", PyObject_GenericGetDict, PyObject_GenericSetDict, NULL, NULL},
    {NULL, NULL, NULL, NULL, NULL}
};
static PyTypeObject ReaderType = {
    PyVarObject_HEAD_INIT(NULL, 0)
    .tp_name = "_native_reads.ObservationReader",
    .tp_basicsize = sizeof(ObservationReader),
    .tp_dealloc = (destructor)reader_dealloc,
    .tp_call = PyVectorcall_Call,
    .tp_vectorcall_offset = offsetof(ObservationReader, vectorcall),
    .tp_flags = Py_TPFLAGS_DEFAULT | Py_TPFLAGS_HAVE_GC | Py_TPFLAGS_HAVE_VECTORCALL,
    .tp_traverse = (traverseproc)reader_traverse,
    .tp_clear = (inquiry)reader_clear,
    .tp_descr_get = reader_bind,
    .tp_dictoffset = offsetof(ObservationReader, dictionary),
    .tp_methods = reader_methods,
    .tp_getset = reader_properties
};
static PyObject *observer(PyObject *module, PyObject *arguments) {
    PyObject *variable, *function;
    int financial;
    if (!PyArg_ParseTuple(arguments, "OOp", &variable, &function, &financial)) return NULL;
    ObservationReader *self = PyObject_GC_New(ObservationReader, &ReaderType);
    if (self == NULL) return NULL;
    self->vectorcall = reader_call;
    self->calls = self->hits = self->evaluations = 0;
    self->variable = Py_NewRef(variable);
    self->function = Py_NewRef(function);
    self->cache_name = PyUnicode_InternFromString(financial ? "financial" : "physical");
    self->dictionary = PyDict_New();
    if (self->dictionary == NULL || self->cache_name == NULL) { Py_DECREF(self); return NULL; }
    PyObject_GC_Track(self);
    return (PyObject *)self;
}

static PyObject *inventory_item(PyObject *self, PyObject *index) {
    if (!PyLong_Check(index))
        return PyObject_CallFunctionObjArgs(python_inventory_item, self, index, NULL);
    Py_ssize_t position = PyNumber_AsSsize_t(index, PyExc_IndexError);
    if (position == -1 && PyErr_Occurred()) return NULL;
    PyObject *normalized = index;
    Py_INCREF(normalized);
    if (position < 0) {
        position += PyList_GET_SIZE(self);
        Py_SETREF(normalized, PyLong_FromSsize_t(position));
        if (normalized == NULL) return NULL;
    }
    PyObject *value = PyList_GetItem(self, position);
    if (value == NULL) { Py_DECREF(normalized); return NULL; }
    int edible = PySet_Contains(food_positions, normalized);
    Py_DECREF(normalized);
    if (edible < 0) return NULL;
    if (edible) return PyNumber_TrueDivide(value, food_scale);
    return Py_NewRef(value);
}

static PyMethodDef inventory_method = {
    "__getitem__", inventory_item, METH_O, "Read ordinary units from the fixed-point inventory."
};

static PyObject *dispatch(PyObject *module, PyObject *const *args,
                          Py_ssize_t count, PyObject *keywords) {
    if (count < 1) {
        PyErr_SetString(PyExc_TypeError, "dispatch requires its Python fallback"); return NULL;
    }
    PyObject *fallback = args[0];
    if (count != 2)
        return PyObject_Vectorcall(fallback, args + 1, count - 1, keywords);
    PyObject *clock = PyObject_GetAttrString(args[1], "_collective_trace_clock");
    if (clock == NULL && PyErr_ExceptionMatches(PyExc_AttributeError)) {
        PyErr_Clear(); clock = Py_NewRef(Py_None);
    }
    if (clock == NULL) return NULL;
    PyObject *trace = PyObject_GetAttrString(args[1], "_run_trace");
    if (trace == NULL && PyErr_ExceptionMatches(PyExc_AttributeError)) {
        PyErr_Clear(); trace = Py_NewRef(Py_None);
    }
    if (trace == NULL) { Py_DECREF(clock); return NULL; }
    PyObject *result = NULL;
    if (trace == Py_None || clock == Py_None) result = Py_NewRef(Py_None);
    else {
        PyObject *method = PyObject_GetAttrString(trace, "emit");
        if (method != NULL) {
            Py_ssize_t fields = keywords == NULL ? 0 : PyTuple_GET_SIZE(keywords);
            PyObject **arguments = PyMem_Malloc((fields + 1) * sizeof(PyObject *));
            if (arguments == NULL) result = PyErr_NoMemory();
            else {
                arguments[0] = clock;
                for (Py_ssize_t i = 0; i < fields; i++) arguments[i + 1] = args[count + i];
                result = PyObject_Vectorcall(method, arguments, 1, keywords);
                PyMem_Free(arguments);
            }
            Py_DECREF(method);
        }
    }
    Py_DECREF(clock); Py_DECREF(trace);
    return result;
}

static PyObject *install_inventory(PyObject *module, PyObject *arguments) {
    PyObject *type, *positions, *scale;
    if (!PyArg_ParseTuple(arguments, "OOO", &type, &positions, &scale)) return NULL;
    if (!PyType_Check(type) || !PyType_IsSubtype((PyTypeObject *)type, &PyList_Type)) {
        PyErr_SetString(PyExc_TypeError, "Inventory must be a list subclass"); return NULL;
    }
    PyObject *original = PyDict_GetItemString(((PyTypeObject *)type)->tp_dict, "__python_getitem__");
    original = original != NULL ? Py_NewRef(original) : PyObject_GetAttrString(type, "__getitem__");
    if (original == NULL) return NULL;
    PyObject *descriptor = PyDescr_NewMethod((PyTypeObject *)type, &inventory_method);
    if (descriptor == NULL) { Py_DECREF(original); return NULL; }
    if (PyObject_SetAttrString(type, "__python_getitem__", original) < 0 ||
        PyObject_SetAttrString(type, "__getitem__", descriptor) < 0) {
        Py_DECREF(original); Py_DECREF(descriptor); return NULL;
    }
    Py_DECREF(descriptor);
    Py_XSETREF(python_inventory_item, original);
    Py_XSETREF(food_positions, Py_NewRef(positions));
    Py_XSETREF(food_scale, Py_NewRef(scale));
    Py_RETURN_NONE;
}

static PyMethodDef methods[] = {
    {"dispatch", (PyCFunction)dispatch, METH_FASTCALL | METH_KEYWORDS, "Forward a region's trace event without copying keywords."},
    {"observer", observer, METH_VARARGS, "Wrap a scoped observation with Python-compatible keys and metadata."},
    {"install_inventory", install_inventory, METH_VARARGS, "Install the optional food inventory reader."},
    {"install_agent", install_agent, METH_VARARGS, "Install optional agent attribute and inventory readers."},
    {NULL, NULL, 0, NULL}
};
static struct PyModuleDef definition = {
    PyModuleDef_HEAD_INIT, "_native_reads", "Optional read acceleration.", -1, methods
};
PyMODINIT_FUNC PyInit__native_reads(void) {
    if (PyType_Ready(&ReaderType) < 0) return NULL;
    PyObject *module = PyModule_Create(&definition);
    if (module != NULL && PyModule_AddStringConstant(module, "SOURCE_SHA256", COC_NATIVE_SOURCE_SHA) < 0)
        Py_CLEAR(module);
    return module;
}
