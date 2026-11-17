#include "market_price.hpp"
#include <cmath>

int main() {
    std::vector<coc::PaidPrice> values{{1, 2, 3}, {5, 1, 2}, {9, 1, 4}};
    coc::record_paid_price(values, 10, 2, 7, 6);
    if (values.size() != 3 || values[0].turn != 5 || values[2].turn != 10) return 1;
    coc::record_paid_price(values, 10, 3, 9, 6);
    if (values.size() != 3 || values[2].units != 5 || values[2].paid != 16) return 2;
    coc::record_paid_price(values, 11, 0, 0, 6);
    if (values.size() != 3) return 3;
}
