// Binary envelope v1. This adapter owns only framing and flow control.
// Business requests retain their authenticated route and stable ID.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <cstdint>
#include <functional>
#include <string>

class MaiSessionWire {
public:
    using Sink = std::function<void(const std::string&,bool)>;
    explicit MaiSessionWire(Sink sink) : send(std::move(sink)) {}

    void write(const std::string& bytes) {
        if (enabled && bytes.size()+8<=96*1024) {
            const auto value = nlohmann::json::parse(bytes,nullptr,false);
            if (value.is_object()) {
                constexpr const char* names[] = {"session.submit","session.commit","session.query","room.sync","heartbeat","session.control","session.invoke","session.resolve","session.lookup"};
                const auto op=value.value("op","");
                for (int n=0;n<9;++n)
                    if (op==names[n]) return send(pack(1,n+1,bytes),true);
            }
        }
        send(bytes,false);
    }

    // A connection always starts in text mode. Only a successful presence
    // response recognized by the session adapter can opt it into binary.
    void negotiate(bool supported) { enabled=supported; }

    bool receive(const std::string& frame, const std::function<void(const std::string&)>& emitFrame) {
        if (!enabled || frame.size()<8 || frame[0]!=1 || frame[2]!=0 ||
            frame[3]<1 || frame[3]>9 || read(frame,4)!=frame.size()-8) return false;
        if (frame[1]==2) {
            emitFrame(frame.substr(8));
            return true;
        }
        if ((frame[1]!=3 && frame[1]!=4) || frame[3]!=4 || frame.size()<=12 ||
            frame.size()>32768+12 || read(frame,8)!=sequence+1 ||
            history.size()+frame.size()-12>1024*1024) return false;
        ++sequence;
        history.append(frame,12,std::string::npos);
        if (frame[1]==4) {
            emitFrame(history);
            history.clear();
        }
        send(pack(5,4,frame.substr(8,4)),true);
        return true;
    }

private:
    static uint32_t read(const std::string& bytes,size_t start) {
        uint32_t value=0;
        for (size_t i=start;i<start+4;++i) value=(value<<8)|uint8_t(bytes[i]);
        return value;
    }
    static std::string pack(char kind,char op,const std::string& data) {
        std::string result{1,kind,0,op};
        for (int shift=24;shift>=0;shift-=8) result.push_back(char((data.size()>>shift)&255));
        return result+data;
    }
    bool enabled=false;
    uint32_t sequence=0;
    std::string history;
    Sink send;
};
