// Local transport harness. The Node fixture simulates platform requests and
// observes normal socket callbacks. It cannot change the destination host.
#include "MaiSessionSyncSocket.h"
#include <MaiThread.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>

void MaiThread::setCurrentName(const std::string&) {}

int main(int argc,char** argv) {
    if (argc!=5 && argc!=6) return 2;
    std::ifstream pem(argv[2]);
    std::string ca((std::istreambuf_iterator<char>(pem)),{});
    std::mutex output;
    MaiSessionSyncSocket socket([&](auto event,const std::string& value) {
        std::lock_guard<std::mutex> lock(output);
        using E=MaiSessionSyncSocket::Event;
        if (event==E::Message) std::cout<<value<<std::endl;
        if (event==E::Connected) std::cout<<"{\"type\":\"connected\"}"<<std::endl;
        if (event==E::Disconnected) std::cout<<"{\"type\":\"disconnected\"}"<<std::endl;
        if (event==E::Error) std::cout<<"{\"type\":\"error\"}"<<std::endl;
    });
    if (!socket.start({"wss://localhost:"+std::to_string(std::stoi(argv[1]))+
            "/api/v1/session-sync/ws",argv[3],ca,{},argv[4],static_cast<unsigned short>(argc==6?std::stoi(argv[5]):0)})) return 3;
    std::string line;
    while (std::getline(std::cin,line)) if (!socket.send(line)) return 4;
    socket.stop();
    return 0;
}
