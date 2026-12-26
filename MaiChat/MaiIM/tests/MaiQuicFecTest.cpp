// Exhaust all pairs for odd and even encrypted packet lengths. Nothing
// generated here is accepted as an authenticated packet by the application.
#include "../MaiQuicFec.h"
#include <cassert>
#include <cstdio>
#include <vector>
using namespace maiquic;
int main() {
    unsigned checked=0;
    for (size_t size:{64,65,301,1200,1449,1450}) {
        std::string data(size,'@');
        for(size_t i=1;i<size;++i) data[i]=char(i*71);
        std::vector<std::string> shards;
        Repair::encode(data,8,[&](const auto& p){shards.push_back(p);});
        assert(shards.size()==8);
        for (size_t i=0;i<8;++i) for(size_t j=0;j<8;++j) if(i!=j) {
            Repair codec;
            bool known=false;
            auto a=shards[i],b=shards[j],original=data;
            assert(!codec.receive("user",a,known) && !known);
            assert(!codec.receive("user",a,known));
            assert(!codec.receive("other",b,known));
            assert(codec.receive("user",b,known) && known && b==data);
            assert(!codec.receive("user",original,known));
            ++checked;
        }
        Repair codec;
        bool known=false;
        auto bad=shards[1];
        bad.back()^=1;
        assert(!codec.receive("user",shards[0],known));
        assert(!codec.receive("user",bad,known));
        assert(codec.receive("user",data,known));
        assert(!codec.receive("user",shards[2],known) && known);
    }
    std::printf("%u ordered erasure recovery pairs, corruption, isolation, deduplication passed\n",checked);
}
