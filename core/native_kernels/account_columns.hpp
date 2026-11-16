#pragma once
#include <Python.h>
#include <array>
#include <cstdint>
#include <vector>

struct AccountRule {
    int stream, recipient, value;
    uint64_t kinds;
};
struct AccountRules {
    PyObject *kind_codes = nullptr;
    std::vector<AccountRule> fields;
    std::vector<unsigned> values_needed;
    ~AccountRules() { Py_XDECREF(kind_codes); }
};
struct AccountColumns {
    std::vector<int> payer, recipient;
    std::vector<uint64_t> kinds;
    std::array<std::vector<double>, 5> values;
    std::array<std::vector<uint8_t>, 5> floating;
};

bool pack_account_events(PyObject *events, const AccountRules &rules,
                         const std::vector<int> &actor_rows, AccountColumns &out);
PyObject *compile_account_rules(PyObject *, PyObject *rules);
PyObject *account_totals(PyObject *, PyObject *arguments);
