#include "career_columns.hpp"
#include <cmath>

namespace career {
namespace {
double minimum(double a, double b) { return b < a ? b : a; }
double maximum(double a, double b) { return b > a ? b : a; }
struct Candidate {
    int64_t index = -1, good = -1;
    double value = 0, food = 0;
    bool hungry = false, poor = false, change = false, unfamiliar = false, setup = false;
};
bool before(const Candidate &a, const Candidate &b) {
    if (b.index < 0) return true;
    if (a.hungry != b.hungry) return a.hungry < b.hungry;
    if (a.poor != b.poor) return a.poor < b.poor;
    if (a.change != b.change) return a.change < b.change;
    if (a.unfamiliar != b.unfamiliar) return a.unfamiliar < b.unfamiliar;
    if (a.setup != b.setup) return a.setup < b.setup;
    if (a.value != b.value) return a.value > b.value;
    return a.good < b.good;
}
Candidate evaluate(const Frame &f, size_t person, size_t index, double value, double retained, bool own) {
    double price = f.context[0];
    if (own && (f.flags[index] & 1)) retained = maximum(0, value) / price;
    double purchase = minimum(f.context[1], maximum(0, value - retained * price) / price);
    double food = minimum(f.workers[Required][person], (f.workers[FoodBase][person] + retained) + purchase);
    Candidate c;
    c.index = index; c.good = f.goods[index]; c.value = value; c.food = food;
    c.hungry = food + f.context[4] < f.workers[NormalFood][person];
    c.poor = value < f.workers[Necessities][person];
    c.change = c.good != f.identities[OldGood][person];
    c.unfamiliar = c.good != f.identities[PrimaryGood][person];
    c.setup = own && (f.flags[index] & 2);
    return c;
}
bool improves(const Frame &f, size_t person, const Candidate &c) {
    return c.value > f.workers[Current][person] + f.context[3] ||
           c.food > f.workers[CurrentFood][person] + f.context[4];
}
}

void solve(const Frame &f, Result &out) {
    for (size_t person = 0; person < f.people; ++person) {
        if (!f.workers[Seeking][person]) continue;
        Candidate best;
        const double penalty = f.workers[Penalty][person];
        for (size_t good = 0; good < f.recipes; ++good) {
            size_t offset = person * f.recipes + good;
            if (!f.present[offset]) continue;
            Candidate c = evaluate(f, person, good, f.values[offset] - penalty, 0, true);
            if (improves(f, person, c) && before(c, best)) best = c;
        }
        for (size_t firm = 0; firm < f.firms; ++firm) {
            if (static_cast<int64_t>(firm) == f.identities[Employer][person]) continue;
            uint8_t reason = f.workers[Eligible][person] ? f.reasons[firm] : 1;
            if (!reason) {
                Candidate c = evaluate(f, person, f.recipes + firm, f.wages[firm] - penalty, f.meals[firm], false);
                bool better = improves(f, person, c);
                reason = better ? 5 : 4;
                if (better && before(c, best)) best = c;
            }
            out.statuses[person * f.firms + firm] = reason;
        }
        if (best.index < 0) continue;
        double current = f.workers[Current][person];
        double delta = best.value - current;
        double food_gain = (best.food - f.workers[CurrentFood][person]) / f.workers[NormalFood][person];
        double gain = maximum(delta / maximum(maximum(std::fabs(current), f.context[2]), f.context[4]), food_gain);
        out.selected[person] = best.index;
        out.metrics[3 * person] = gain;
        out.metrics[3 * person + 1] = delta;
        out.metrics[3 * person + 2] = best.value;
    }
}
}
