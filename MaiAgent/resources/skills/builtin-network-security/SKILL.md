---
name: builtin-network-security
description: Choose local network, TLS, certificate and archive tools with explicit data and output boundaries.
---

# Network and security workflows

Browse `tool_help({"arguments":["network-security","-h"]})` and use
`tool_search` to load the exact schema of a listed tool. This App may expose a
bundled curl/OpenSSL command or typed crypto tools depending on platform. Do
not assume that a system shell executable or native `-h` exists for every entry.

Separate local inspection from external actions. A digest or certificate parse
can be local; curl, upload, SSH and HTTP requests can transmit user data. Use the
actual tool's URL, host, method, body and permission contract. Never paste a
credential into a URL, a command-line argument, a report or a temporary example.

For a certificate problem, inspect the certificate and its validity/chain
information before proposing configuration changes. Do not disable TLS
verification to make a request appear successful. For hashing, choose the
registered digest algorithm and compare the complete bytes/hash from the same
artifact; matching filenames are insufficient.

For HTTP diagnostics, distinguish transport error, status, content type and
application error. An HTTP200 alone does not establish API success, and an
HTML proxy failure is not valid JSON. Preserve redirect/protocol and body-size
limits. Avoid repeated external probes when a local fixture or returned error
already answers the question.

For compression/archive work, preserve input files, choose new destinations and
respect expansion/path limits. A compression codec is not automatically an
archive extractor. Ask for the actual operation schema before attempting a
format or mode that the tool has not declared.

Report exactly what was observed. These instructions do not authorize remote
writes, service restarts, data export or vendor calls beyond the user's task.

## In-process curl subset

curl accepts one HTTP(S) URL/--url and a bounded allowlist: -X/--request,
-H/--header, -d/--data (literal or @workspace-file), -T/--upload-file,
-F/--form (name=value or name=@workspace-file), --form-string, -A/--user-agent,
-b/--cookie (string or workspace file), -c/--cookie-jar (new workspace file),
-L/--location, --max-redirs (0..5), -I/--head, --compressed, -s/--silent,
-i/--include, -v/--verbose and -S/--show-error. It is not arbitrary upstream curl
or a generic -h interface. Redirects require -L; cross-origin hops drop custom
headers, explicit cookies and user-agent. verbose/include retain structured output.

Use output_path for a new download; otherwise the returned body is bounded.
text_only=true extracts readable HTML. Use web_search for search and web_fetch
for article extraction, not search-engine scraping or anti-bot bypass. Keep the
actual approval, workspace/upload, body-size and timeout limits.

## Session-owned mobile browser

When mobile_browser is listed, it controls one in-App page in this session,
not Safari/Chrome or another App. Use it for JavaScript, interaction/screenshots;
prefer curl/text_only or web_fetch for simple reading. The actual input wraps
request, for example {request:{action:"observe"}}, not root-level action fields.

Open starts a page under host presentation control. Observe first; use its exact
snapshot_id, element_id, label and URL. Screenshot also needs that observed URL.
Observe after click/type to verify the intended result. Passwords require manual
entry, and the tool grants no login/captcha bypass.

On iOS, observe waits up to wait_ms (default5000, max10000) for usable DOM and
can return loading/partial rather than ready. Unchanged same-document controls,
including independent form inputs, may retain identities; navigation or changed
targets need another observation. file_selection_required means the user must
open the page and select through the system picker, then observe again. A
successful dispatch is not proof of completion or additional App permission.
