#include "market_funding.hpp"

int main() {
    auto q = coc::market_funding_quote(3, 10, 20, 5, false, 5);
    if (q.withdrawal != 10 || q.borrowing != 5 || q.capacity != 5 ||
        q.required != 7 || q.available != 18 || q.funded) return 1;
    q = coc::market_funding_quote(3, 10, 8, 100, true, 2);
    if (q.withdrawal != 2 || q.borrowing != 0 || q.required != 3 || q.funded) return 2;
    q = coc::market_funding_quote(12, 10, 8, 100, false, 5);
    if (q.withdrawal != 0 || q.borrowing != 0 || !q.funded) return 3;
}
