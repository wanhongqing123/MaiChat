# macOS 会话列表滚动与视频拖入独立验收

2026-12-07，本端消费共享产品 `005e4453a714c67c9f37f0a5ef991ca68a1218b8`（包含列表修复fb844e28）。随后快进c65d66964仅补Windows文档，无Qt产品变化。本端不重复修改Qt产品，保留iOS工作区。

复现操作：普通IM选中一会话，左列表向下滚动，再刷新状态、按住滑块刷新并继续拖动、置顶重排及更新未读；预期左侧可见首项与偏移保持，右侧选中peer不变。另将自有有效mp4/mov拖到输入框正文及边框，预期按Copy接收，原文件与已有草稿不变，发送使用原视频payload。

用户16.6秒Mac录屏已只读查看，确有左列表滚动回跳、右聊天保持的现象；个人录屏不提交。旧clear+重选的Windows RED由house提供，本端没有另跑旧产品Mac RED，不将跨平台结果充作Mac结果。

## 实际Cocoa结果

复用 `.cache/remote-tool-cards-20261202/build`，Release OFF/OFF，Qt6.12、原生Cocoa。证据 `.cache/mac-sidebar-dnd-20261207/`。

- main_window_layout_test八函数（含三个新列表槽、排序/未读/缩放旧槽），含init/cleanup共10通过、0失败、0跳过。日志sidebar.log：刷新前value914、首项peer11/top=-50、selectedpeer00，连续三次刷新完全相同。真实held-drag与重排槽通过。已查看before及after-2截图，列表锚点及右侧会话一致。
- composer_text_edit_drop_test共21通过、0失败、0跳过，覆盖共享Qt输入框frame/viewport、Copy协商、原文件与草稿保留。Windows专用OLE两行未在Mac运行，不能称Mac原生Finder拖放已过。
- IM有效视频四数据行及旧file/image两函数，含init/cleanup共8通过、0失败、0跳过。已查看mp4-frame及mov-viewport截图，附件与原配文同时保留；实际FakeSDK核对原video payload，未联系真实账号发送。
- Creator四函数覆盖文件引用、Copy、纯文本mime及忙时steering，含各数据行与init/cleanup共15通过、0失败、0跳过。本轮不是完整Panel套件。

正常maichat构建0；独立CFFIXED_USER_HOME启动正常App `--smoke`退出0。可执行文件182918872字节，SHA256 `7482b99fcc2341fa324952f8c11321b69ce3ca5271736505f6ff643865899fdc`，normal-proof.json与smoke.log保留。用户运行中的/Applications/MaiChat.app没有替换或停止，公开5.0.5资产未动。本轮无需临时应用复制，保留活动build、小证据及独立smoke profile供追溯。

Creator精确数据行（creator.log）：localFileDropKeepsDraftAndSendsReferences 2行 viewport/editor-frame；localFileDropsNegotiateCopyWithoutMovingSources 4行 viewport-copy/frame-copy/viewport-move-only/frame-move-only；composerTextMimeUsesOnlyLiteralText 6行 plain/html/markdown/qrichtext/markdown-only/html-only；busyComposerAcceptsOrderedSteeringWithoutStopping 1行。13数据行加init/cleanup=15，不与Windows另一组选槽10/0混算；未为计数差异重跑或修改断言。
