# Mobile account tools and Codex controls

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

clang++ -std=c++17 -fsanitize=address,undefined -fno-omit-frame-pointer -g \
  -IMaiChat/MobileAgentAdapter -IMaiChat/Conversation -IMaiAgent/third_party/nlohmann \
  MaiChat/MobileAgentAdapter/tests/MaiMobileCodexProjectionTests.cpp \
  MaiChat/MobileAgentAdapter/MaiMobileCodexProjection.cpp \
  MaiChat/Conversation/MaiCodexConversationProjection.cpp \
  MaiChat/Conversation/MaiConversationProtocol.cpp -o <cache>/mobile-projection-test
<cache>/mobile-projection-test MaiChat/Conversation/tests/fixtures
```

The first test covers live metadata, Stop, account revocation, one-way retirement,
replay and concurrent callback-scope destruction. The second consumes original
native recordings and checks the Swift/JNI display DTO's receipts, history
cursors, questions, approvals and actual model selection. Neither substitutes
for platform App execution, a real SDK send or cloud transfer.
