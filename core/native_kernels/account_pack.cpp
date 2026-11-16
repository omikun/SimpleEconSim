#include "account_columns.hpp"
#include <cmath>

namespace {
bool number(PyObject *value, double &result, uint8_t &floating) {
    if (value && PyFloat_CheckExact(value)) {
        result = PyFloat_AS_DOUBLE(value); floating = 1;
        return std::isfinite(result);
    }
    if (value && PyLong_CheckExact(value)) {
        int overflow = 0;
        long n = PyLong_AsLongAndOverflow(value, &overflow);
        // Bound integer terms so both double conversion and all partial integer
        // sums remain exact. Unusual or huge values retain Python's reference.
        if (overflow || n < -(1L << 26) || n > (1L << 26)) return false;
        result = static_cast<double>(n); floating = 0; return true;
    }
    return false;
}
int actor_row(PyObject *value, const std::vector<int> &rows) {
    if (value == Py_None) return -1;
    if (!value || !PyLong_CheckExact(value)) return -2;
    int overflow = 0;
    long id = PyLong_AsLongAndOverflow(value, &overflow);
    if (overflow || id < 0 || static_cast<size_t>(id) >= rows.size()) return -1;
    return rows[id];
}
bool value_column(PyObject *event, unsigned column, double &out, uint8_t &floating) {
    PyObject *amount = PyDict_GetItemString(event, "amount");
    if (column == 0) return number(amount, out, floating);
    if (column == 4) return number(PyDict_GetItemString(event, "quantity"), out, floating);
    if (column == 2) {
        double debt; uint8_t debt_float;
        if (!number(amount, out, floating) ||
            !number(PyDict_GetItemString(event, "debt_credit"), debt, debt_float)) return false;
        out += debt; floating |= debt_float; return true;
    }
    PyObject *detail = PyDict_GetItemString(event, "detail");
    if (!detail || !PyDict_CheckExact(detail)) return false;
    if (column == 1) {
        PyObject *kind = PyDict_GetItemString(event, "kind");
        if (PyUnicode_CompareWithASCIIString(kind, "spot_sale") == 0) {
            PyObject *receipt = PyDict_GetItemString(detail, "cash_receipt");
            if (!receipt) receipt = PyDict_GetItemString(detail, "seller_receipt");
            return number(receipt ? receipt : amount, out, floating);
        }
        return number(amount, out, floating);
    }
    PyObject *interest = PyDict_GetItemString(detail, "interest_paid");
    if (!interest) { out = 0; floating = 1; return true; }
    if (!number(interest, out, floating)) return false;
    out = out > 0 ? out : 0.0; floating = 1; return true;
}
} // namespace

bool pack_account_events(PyObject *events, const AccountRules &rules,
                         const std::vector<int> &actor_rows, AccountColumns &out) {
    if (!PyList_CheckExact(events)) return false;
    Py_ssize_t count = PyList_GET_SIZE(events);
    // Keep a conservative limit for exact bounded integer partial sums and size.
    if (count > 1000000) return false;
    out.payer.reserve(count); out.recipient.reserve(count); out.kinds.reserve(count);
    for (unsigned c = 0; c < 5; ++c) {
        out.values[c].reserve(count); out.floating[c].reserve(count);
    }
    for (Py_ssize_t i = 0; i < count; ++i) {
        PyObject *event = PyList_GET_ITEM(events, i);
        if (!PyDict_CheckExact(event)) return false;
        PyObject *kind = PyDict_GetItemString(event, "kind");
        if (!kind || !PyUnicode_CheckExact(kind)) return false;
        PyObject *code = PyDict_GetItemWithError(rules.kind_codes, kind);
        if (PyErr_Occurred()) return false;
        if (!code) continue; // No metric consumes this event kind.
        int payer = actor_row(PyDict_GetItemString(event, "payer_id"), actor_rows);
        int recipient = actor_row(PyDict_GetItemString(event, "recipient_id"), actor_rows);
        if (payer == -2 || recipient == -2) return false;
        if (payer < 0 && recipient < 0) continue;
        unsigned index = static_cast<unsigned>(PyLong_AsLong(code));
        out.payer.push_back(payer); out.recipient.push_back(recipient);
        out.kinds.push_back(UINT64_C(1) << index);
        for (unsigned c = 0; c < 5; ++c) {
            double value = 0; uint8_t floating = 0;
            if ((rules.values_needed[index] & (1U << c)) &&
                !value_column(event, c, value, floating)) return false;
            out.values[c].push_back(value); out.floating[c].push_back(floating);
        }
    }
    return true;
}
