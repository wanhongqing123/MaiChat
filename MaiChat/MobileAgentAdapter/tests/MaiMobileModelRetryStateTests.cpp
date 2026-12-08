#include "MaiMobileModelRetryState.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "CHECK line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static MaiEvent event(MaiEventType kind, const char* session, const char* turn) {
    MaiEvent value;
    value.type = kind; value.sessionId = session; value.turnId = turn;
    return value;
}
static MaiEvent start(const char* session, const char* turn) {
    auto value = event(MaiEventType::SessionStatus, session, turn);
    value.detail = "running";
    return value;
}
static MaiEvent retry(const char* session, const char* turn, int attempt = 1, int limit = 5,
                      long delay = 250, bool waiting = false) {
    auto value = event(MaiEventType::ModelRequestRetrying, session, turn);
    value.modelRetry = MaiModelRetryStatus{attempt, limit, delay, waiting};
    return value;
}
int main() {
    MaiMobileModelRetryState state;
    state.observe(retry("a", "one"));
    CHECK(!state.current("a", "one", true)); // unknown turn has no authority
    state.observe(start("a", "one")); state.observe(start("b", "other"));
    state.observe(retry("a", "one", 2)); state.observe(retry("b", "other", 3));
    CHECK(state.current("a", "one", true)->status.attempt == 2);
    CHECK(state.current("b", "other", true)->status.attempt == 3);
    CHECK(state.current("a", "one", true)->status.attempt == 2); // non-consuming
    CHECK(!state.current("a", "two", true)); CHECK(!state.current("a", "one", false));
    auto untyped = event(MaiEventType::ModelRequestRetrying, "a", "one");
    untyped.detail = "Reconnecting to model 5/5 (waiting 8000 ms)";
    state.observe(untyped); CHECK(state.current("a", "one", true)->status.attempt == 2);
    state.observe(retry("a", "one", 6, 5)); state.observe(retry("a", "one", 1, 5, -1));
    CHECK(state.current("a", "one", true)->status.attempt == 2);
    state.observe(retry("a", "one", 4, 0, 500, true));
    CHECK(state.current("a", "one", true)->status.waitingForConnection);
    state.observe(start("a", "two")); CHECK(!state.current("a", "two", true));
    state.observe(retry("a", "one")); CHECK(!state.current("a", "two", true));
    state.observe(retry("a", "two"));
    state.observe(event(MaiEventType::SessionIdle, "a", "one"));
    CHECK(state.current("a", "two", true)); // old terminal cannot clear new progress
    auto delta = event(MaiEventType::MessagePartDelta, "a", "");
    delta.messageId = "one"; delta.field = "text"; delta.delta = "old output";
    state.observe(delta); CHECK(state.current("a", "two", true));
    delta.messageId = "two"; delta.field = "output";
    state.observe(delta); CHECK(state.current("a", "two", true)); // a tool is not model progress
    delta.field = "text"; state.observe(delta); CHECK(!state.current("a", "two", true));
    auto steering = event(MaiEventType::TurnSteeringApplied, "a", "two");
    steering.messageId = "segment"; state.observe(steering); state.observe(retry("a", "two"));
    delta.messageId = "segment"; state.observe(delta); CHECK(!state.current("a", "two", true));
    state.observe(retry("a", "two")); state.observe(event(MaiEventType::SessionError, "a", "two"));
    state.observe(retry("a", "two")); CHECK(!state.current("a", "two", true));
    state.observe(start("a", "two")); CHECK(!state.current("a", "two", true)); // no closed-turn revival
    state.observe(start("a", "three")); state.observe(retry("a", "three"));
    state.observe(event(MaiEventType::SessionDeleted, "a", ""));
    state.observe(retry("a", "three")); state.observe(start("a", "four"));
    CHECK(!state.current("a", "four", true));
    state.observe(event(MaiEventType::SessionCreated, "a", ""));
    state.observe(start("a", "four")); state.observe(retry("a", "four"));
    auto clear = event(MaiEventType::SessionUpdated, "a", ""); clear.field = "clear";
    state.observe(clear); CHECK(!state.current("a", "four", true));
    state.clear(); state.observe(retry("b", "other")); CHECK(!state.current("b", "other", true));
    std::puts("Mobile typed retry lifecycle checks passed");
}
