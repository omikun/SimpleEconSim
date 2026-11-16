#include "career_columns.hpp"
#include "py_ref.hpp"
#include <cmath>
#include <cstring>
#include <new>

namespace {
uint64_t frames = 0, people = 0, candidate_capacity = 0;
template<class T> bool column(PyObject *value, const char *format, std::vector<T> &out) {
    Py_buffer view{};
    if (PyObject_GetBuffer(value, &view, PyBUF_CONTIG_RO | PyBUF_FORMAT) < 0) {
        PyErr_Clear(); return false;
    }
    bool valid = view.ndim == 1 && view.format && std::strcmp(view.format, format) == 0 &&
                 view.itemsize == sizeof(T) && view.len >= 0 && view.len % sizeof(T) == 0 &&
                 view.len / sizeof(T) <= 10000000;
    try {
        if (valid) {
            out.resize(view.len / sizeof(T));
            if (view.len) std::memcpy(out.data(), view.buf, view.len);
        }
    } catch (...) { PyBuffer_Release(&view); throw; }
    PyBuffer_Release(&view);
    return valid;
}
template<size_t N, class T> bool columns(PyObject *value, const char *format, std::array<std::vector<T>, N> &out) {
    if (!PyTuple_CheckExact(value) || PyTuple_GET_SIZE(value) != N) return false;
    for (size_t i = 0; i < N; ++i) if (!column(PyTuple_GET_ITEM(value, i), format, out[i])) return false;
    return true;
}
bool finite(const std::vector<double> &values) {
    for (double value : values) if (!std::isfinite(value) || std::fabs(value) > 1e100) return false;
    return true;
}
bool dimensions(career::Frame &f) {
    f.people = f.workers[0].size(); f.firms = f.wages.size();
    if (f.goods.size() < f.firms) return false;
    f.recipes = f.goods.size() - f.firms;
    if (f.people > 1000000 || f.recipes > 1000000 || f.firms > 1000000 ||
        f.people * (f.recipes + f.firms) > 10000000) return false;
    for (const auto &c : f.workers) if (c.size() != f.people || !finite(c)) return false;
    for (const auto &c : f.identities) if (c.size() != f.people) return false;
    for (auto i : f.identities[career::Employer]) if (i < -1 || i >= static_cast<int64_t>(f.firms)) return false;
    for (auto reason : f.reasons) if (reason > 3) return false;
    for (size_t i = 0; i < f.people; ++i) if (f.workers[career::NormalFood][i] <= 0) return false;
    return f.values.size() == f.people * f.recipes && f.present.size() == f.values.size() &&
        f.reasons.size() == f.firms && f.meals.size() == f.firms && f.flags.size() == f.goods.size() &&
        f.context.size() == 5 && f.context[0] > 0 && f.context[2] > 0 &&
        finite(f.values) && finite(f.wages) && finite(f.meals) && finite(f.context);
}
}

PyObject *career_proposals(PyObject *, PyObject *arguments) {
    PyObject *w, *ids, *values, *present, *wages, *reasons, *meals, *goods, *flags, *context;
    if (!PyArg_ParseTuple(arguments, "OOOOOOOOOO", &w, &ids, &values, &present, &wages, &reasons,
                          &meals, &goods, &flags, &context)) return nullptr;
    try {
        career::Frame f;
        if (!columns(w, "d", f.workers) || !columns(ids, "q", f.identities) ||
            !column(values, "d", f.values) || !column(present, "B", f.present) ||
            !column(wages, "d", f.wages) || !column(reasons, "B", f.reasons) ||
            !column(meals, "d", f.meals) || !column(goods, "q", f.goods) || !column(flags, "B", f.flags) ||
            !column(context, "d", f.context) || !dimensions(f)) return Py_NewRef(Py_None);
        ++frames; people += f.people; candidate_capacity += f.people * (f.recipes + f.firms);
        career::Result result{std::vector<int64_t>(f.people, -1), std::vector<double>(3 * f.people),
                              std::vector<uint8_t>(f.people * f.firms)};
        Py_BEGIN_ALLOW_THREADS
        career::solve(f, result);
        Py_END_ALLOW_THREADS
        PyRef selected(PyBytes_FromStringAndSize(reinterpret_cast<const char *>(result.selected.data()), result.selected.size() * sizeof(int64_t)));
        PyRef metrics(PyBytes_FromStringAndSize(reinterpret_cast<const char *>(result.metrics.data()), result.metrics.size() * sizeof(double)));
        PyRef statuses(PyBytes_FromStringAndSize(reinterpret_cast<const char *>(result.statuses.data()), result.statuses.size()));
        if (!selected || !metrics || !statuses) return nullptr;
        return PyTuple_Pack(3, selected.get(), metrics.get(), statuses.get());
    } catch (const std::bad_alloc &) { return PyErr_NoMemory(); }
}

PyObject *career_proposal_stats(PyObject *, PyObject *) {
    return Py_BuildValue("{sK,sK,sK}", "frames", static_cast<unsigned long long>(frames),
        "people", static_cast<unsigned long long>(people),
        "candidate_capacity", static_cast<unsigned long long>(candidate_capacity));
}
