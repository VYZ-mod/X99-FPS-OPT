#include "../core/rb_hot_thread_select.hpp"
#include <cassert>
#include <iostream>
#include <vector>
int main() {
    std::vector<rbhot::Sample> out;
    assert(rbhot::select_dynamic({{1,1000},{2,500},{3,125},{4,124},{5,0}},out));
    assert(out.size()==3 && out[0].tid==1 && out[2].tid==3);
    std::vector<rbhot::Sample> twelve;
    for (unsigned i=1;i<=12;i++) twelve.push_back({i,1000-(i-1)*50});
    assert(rbhot::select_dynamic(twelve,out));
    assert(out.size()==12 && out.front().tid==1);
    assert(rbhot::select_dynamic({{9,1000},{10,100}},out));
    assert(out.size()==1 && out[0].tid==9);
    /* Detection has no artificial 16- or 32-TID cap. */
    for (unsigned count : {17u,32u,33u,64u,96u}) {
        std::vector<rbhot::Sample> many;
        for (unsigned i=1;i<=count;i++) many.push_back({i,10000-i*10});
        assert(rbhot::select_dynamic(many,out));
        assert(out.size()==count && out.front().tid==1 && out.back().tid==count);
    }
    assert(!rbhot::select_dynamic({},out));
    assert(!rbhot::select_dynamic({{1,0},{2,0}},out));
    assert(!rbhot::select_dynamic({{1,10},{1,20}},out));
    std::cout << "A2.1 dynamic hot-thread selection (uncapped detection): PASS\n";
}
