#pragma once
#include <Python.h>
#include <array>
#include <cstdint>
#include <vector>

namespace career {
enum Worker { Current, CurrentFood, NormalFood, Necessities, Penalty, Required, FoodBase, Eligible, Seeking, WorkerCount };
enum Identity { OldGood, PrimaryGood, Employer, IdentityCount };
struct Frame {
    std::array<std::vector<double>, WorkerCount> workers;
    std::array<std::vector<int64_t>, IdentityCount> identities;
    std::vector<double> values, wages, meals, context;
    std::vector<uint8_t> present, reasons, flags;
    std::vector<int64_t> goods;
    size_t people = 0, recipes = 0, firms = 0;
};
struct Result {
    std::vector<int64_t> selected;
    std::vector<double> metrics;
    std::vector<uint8_t> statuses;
};
void solve(const Frame &, Result &);
}
PyObject *career_proposals(PyObject *, PyObject *);
PyObject *career_proposal_stats(PyObject *, PyObject *);
