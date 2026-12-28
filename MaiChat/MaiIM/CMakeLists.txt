cmake_minimum_required(VERSION 3.22)
include("${CMAKE_CURRENT_LIST_DIR}/../MaiChatVersion.cmake")
project(MaiIM VERSION ${MAICHAT_RELEASE_VERSION} LANGUAGES CXX)

set(MAIIM_API MaiIM.h MaiIMC.h SessionClient.h ../IM/Message.h ../IM/Conversation.h ../IM/IMessageManager.h
    ../IM/IConversationManager.h ../IM/IGroupManager.h ../IM/IFriendshipManager.h
    ../IM/IIMClient.h ../IM/IIMEvents.h ../IM/SessionTransport.h MaiIMChat.h MaiIMStudioClient.h)
add_library(MaiIM STATIC MaiIM.cpp ${MAIIM_API})
add_library(MaiIM::MaiIM ALIAS MaiIM)
target_compile_features(MaiIM PUBLIC cxx_std_17)
target_include_directories(MaiIM PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>")
set_target_properties(MaiIM PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(MaiIM PRIVATE /utf-8 /EHsc)
    set_property(TARGET MaiIM PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

if(PROJECT_IS_TOP_LEVEL)
    # Keep portable protocol-only test builds on other hosts. Both release
    # targets always include the native transport; no TLS-only package.
    if(APPLE OR MSVC)
        include(StandaloneSessions.cmake)
    endif()
    enable_testing()
    add_executable(MaiIMDeliveryTest tests/DeliveryTest.cpp)
    target_link_libraries(MaiIMDeliveryTest PRIVATE MaiIM::MaiIM)
    target_compile_options(MaiIMDeliveryTest PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME delivery COMMAND MaiIMDeliveryTest)
    add_executable(MaiIMSessionRequestsTest tests/SessionRequestsTest.cpp)
    target_compile_features(MaiIMSessionRequestsTest PRIVATE cxx_std_17)
    target_compile_options(MaiIMSessionRequestsTest PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME session_requests COMMAND MaiIMSessionRequestsTest)
    install(TARGETS MaiIM ARCHIVE DESTINATION lib)
    # Only standalone packaging needs Python. Embedded builds keep their
    # existing toolchains and consume the same modular headers directly.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(notices "${CMAKE_CURRENT_BINARY_DIR}/LICENSE.MaiChat")
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/include/MaiIM.h" "${notices}"
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/export-header.py"
                "${CMAKE_CURRENT_BINARY_DIR}/include/MaiIM.h" "${notices}"
        DEPENDS ${MAIIM_API} release.py export-header.py ../../LICENSE
            ../../MaiAgent/third_party/openssl/LICENSE.txt ../../MaiAgent/third_party/curl/COPYING
            ../../MaiAgent/third_party/websocketpp/COPYING ../../MaiAgent/third_party/asio/asio/COPYING
            ../../MaiAgent/third_party/asio/asio/LICENSE_1_0.txt VERBATIM)
    add_custom_target(MaiIMHeader ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/include/MaiIM.h" "${notices}")
    if(APPLE OR MSVC)
        add_executable(MaiIMSessionApiTest tests/SessionApiTest.c)
        set_target_properties(MaiIMSessionApiTest PROPERTIES LINKER_LANGUAGE CXX)
        add_executable(MaiIMQuicSessionClient tests/QuicSessionClient.cpp)
        foreach(consumer MaiIMSessionApiTest MaiIMQuicSessionClient)
            add_dependencies(${consumer} MaiIMHeader)
            target_include_directories(${consumer} BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/include")
            target_link_libraries(${consumer} PRIVATE MaiIM::MaiIM)
        endforeach()
        add_test(NAME session_c_api COMMAND MaiIMSessionApiTest)
        add_test(NAME session_cpp_api COMMAND MaiIMQuicSessionClient --self-test)
    endif()
    add_executable(MaiIMMessageManagerTest tests/MessageManagerTest.cpp)
    add_dependencies(MaiIMMessageManagerTest MaiIMHeader)
    target_include_directories(MaiIMMessageManagerTest BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/include")
    target_link_libraries(MaiIMMessageManagerTest PRIVATE MaiIM::MaiIM)
    target_compile_options(MaiIMMessageManagerTest PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME message_manager COMMAND MaiIMMessageManagerTest)
    add_test(NAME restart_native COMMAND MaiIMMessageManagerTest maiim)
    # Exercise the installed-header surface against the repo's real service
    # routers without linking Tencent, Qt or requiring a production login.
    option(MAIIM_TEST_ACCOUNT_SERVICE "Run the local SDK and account service round trip" OFF)
    if(MAIIM_TEST_ACCOUNT_SERVICE)
        find_program(MAIIM_NODE node REQUIRED)
        add_executable(MaiIMChatRoundTrip tests/ChatRoundTrip.cpp)
        add_dependencies(MaiIMChatRoundTrip MaiIMHeader)
        target_include_directories(MaiIMChatRoundTrip BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/include")
        target_link_libraries(MaiIMChatRoundTrip PRIVATE MaiIM::MaiIM)
        add_test(NAME account_chat_round_trip COMMAND "${MAIIM_NODE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../services/auth/maiim-chat-roundtrip.js"
            "$<TARGET_FILE:MaiIMChatRoundTrip>")
        set_tests_properties(account_chat_round_trip PROPERTIES TIMEOUT 40)
    endif()
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/include/MaiIM.h" DESTINATION include)
    install(FILES "${notices}" DESTINATION .)
    install(FILES LICENSE.nlohmann-json DESTINATION .)
endif()
