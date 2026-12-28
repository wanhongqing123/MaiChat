// Local transport harness. The Node fixture simulates platform requests and
// observes normal socket callbacks. It cannot change the destination host.
#ifdef MAICHAT_SESSION_SYNC_TEST
#include "../SessionClient.h"
#include <MaiThread.h>
void MaiThread::setCurrentName(const std::string&) {}
#else
// The packaged smoke client must not see the checkout or host agent headers.
#include <MaiIM.h>
#endif
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>

int main(int argc,char** argv) {
    if (argc==2 && std::string(argv[1])=="--self-test") {
        MaiIM::SessionClient socket([](auto,const auto&){});
        socket.stop();
        return socket.isConnected() ? 1 : 0;
    }
    if (argc!=5 && argc!=6) return 2;
    std::ifstream pem(argv[2]);
    std::string ca((std::istreambuf_iterator<char>(pem)),{});
    std::mutex output;
    MaiIM::SessionClient socket([&](auto event,const std::string& value) {
        std::lock_guard<std::mutex> lock(output);
        using E=MaiIM::SessionClient::Event;
        if (event==E::Message) std::cout<<value<<std::endl;
        if (event==E::Connected) std::cout<<"{\"type\":\"connected\"}"<<std::endl;
        if (event==E::Disconnected) std::cout<<"{\"type\":\"disconnected\"}"<<std::endl;
        if (event==E::Error) std::cout<<"{\"type\":\"error\"}"<<std::endl;
    });
    std::string host="localhost";
    const auto port=std::to_string(std::stoi(argv[1]));
    const auto tls=argc==6?std::to_string(std::stoi(argv[5])):"0";
#ifdef MAICHAT_SESSION_SYNC_TEST
    if (std::getenv("MAIIM_TEST_IP_ROUTES")) {
        // The TLS identity cannot resolve. The first numeric endpoint is
        // intentionally silent so both fallback and SNI are exercised.
        host="session-test.invalid";
        socket.setNodes("[{\"ip\":\"127.0.0.2\",\"quic\":"+port+",\"tls\":0,\"wss\":443},"
                        "{\"ip\":\"127.0.0.1\",\"quic\":"+port+",\"tls\":"+tls+",\"wss\":443}]");
    }
#endif
    if (!socket.start({"wss://"+host+":"+port+
            "/api/v1/session-sync/ws",argv[3],ca,{},argv[4],static_cast<unsigned short>(argc==6?std::stoi(argv[5]):0)})) return 3;
    std::string line;
    while (std::getline(std::cin,line)) if (!socket.send(line)) return 4;
    socket.stop();
    return 0;
}
