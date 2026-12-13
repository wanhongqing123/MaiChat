# Mobile account tool controls

The platform C ABI is tested with owned native recordings, never user messages.
The tests below use only the existing compiler and pinned JSON headers.
Run from the repository root into a task-owned existing cache directory:

```sh
clang++ -std=c++17 -fsanitize=address,undefined -fno-omit-frame-pointer -g -pthread \
  -IMaiChat/MaiChatTools -IMaiChat/MobileAgentAdapter -IMaiAgent/include \
  -IMaiAgent/third_party/nlohmann \
  MaiChat/MobileAgentAdapter/tests/MaiMobileToolInvocationTests.cpp \
  MaiChat/MaiChatTools/MaiMobileToolInvocation.cpp MaiAgent/Agent/MaiIdGenerator.cpp \
  -o <cache>/mobile-invocation-test
<cache>/mobile-invocation-test

```

The test covers live metadata, Stop, account revocation, one-way retirement,
replay and concurrent callback-scope destruction. Platform UI and delivery need separate verification.
