# Agent header provider and disclosure affordance

The user's two annotated screenshots request a larger tool-summary disclosure
arrow and identification of the current model provider above context usage.
Keep the current context numbers, history and expansion behavior unchanged.

Use the shared AgentToolGroupWidget for the larger chevron so local and remote
tool summaries remain consistent. Give the indicator independent typography and
space rather than enlarging all summary text. It remains part of the existing
summary button's click target and must not intercept mouse events.

In the local AgentChatPanel header add a centered provider line above the context
row, retaining the existing compact header height and existing more-panel model
selection. Resolve the current session's effective model before consulting the
existing exact MaiCloudModelCatalog; do not infer provider from a model prefix,
credential state, previous session or screenshot contents. Show the known provider
name with the actual model in its tooltip. Unknown models say provider unconfirmed;
no model hides the provider. This is display only, with no network request or
model configuration mutation.

Verify current-session switching and stale host status labels, unknown models,
summary toggling/click behavior and usable arrow size at normal UI zoom. Capture
actual production widgets with owned data for narrow/wide visual inspection.
Run through the official Windows test wrapper and the normal App build; Mac may
validate the same final sources. The skill-creator work continues independently.
No released or installed App is changed by this source-only request.
