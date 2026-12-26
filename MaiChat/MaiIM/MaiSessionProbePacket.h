// Stateless, non-amplifying path samples. The first byte has both QUIC
// header bits clear and the marker is distinct from repair symbols.
#pragma once
#include <string>

namespace maisession {
constexpr size_t probeSize=17; // marker, 96 random bits, occupancy percent
inline bool probeRequest(const std::string& wire) {
    return wire.size()==probeSize && wire.compare(0,4,"\x19MP1")==0 && wire.back()==0;
}
inline void answerProbe(std::string& wire,unsigned occupancy) {
    wire[2]='R';
    wire.back()=char(occupancy>100?100:occupancy);
}
} // namespace maisession
