# 工具栏稳定性与标注操作修复

选工具后，编辑会话在工具栏定位完成之后重新激活全屏遮罩。两个窗口都是顶层置顶窗口，重新激活时遮罩可能盖住工具栏。撤销和重做还会重复设置相同的窗口区域、按钮位置和整栏重绘。先修正层级与重绘，再扩展现有标注编辑。

| 源码位置 | 修改方案 |
| --- | --- |
| src/ui/SelectionOverlay.h 8–17、47–53；src/ui/SelectionOverlay.cpp 447–457、476–542；src/app/CaptureSession.h 63–94；src/app/CaptureSession.cpp 271–337、398–516、518–577、698–799、921–974、976–1018、1055–1085、1203–1232、1366–1400 | 恢复编辑焦点时避免重复激活遮罩。遮罩激活和编辑入口统一校正工具栏层级，工具栏只在确实被遮罩挡住时无激活置顶。撤销和重做只在裁剪区域或选中态影响布局时更新工具栏。 |
| src/ui/CaptureUiLayout.h 19–50、src/ui/CaptureUiLayout.cpp 20–104；src/ui/AnnotationToolbar.h 13–77、src/ui/AnnotationToolbar.cpp 228–347、453–555、558–644、670–742 | 区分平移、尺寸变化和控件重排。尺寸不变时复用窗口区域；几何与标题没变的按钮保留原位置和提示。撤销状态只重绘有变化的按钮。将创建新标注和编辑已选标注的参数分别绑定到实际对象。文字弹窗支持预填现有文字，继续使用原生输入法。 |
| src/editor/AnnotationDocument.h 14–62、src/editor/AnnotationDocument.cpp 7–30、45–104；src/app/CaptureSession.h 70–95、135–157、src/app/CaptureSession.cpp 29–37、474–576、646–696、725–799、803–974 | 在选区工具下选中标注后，可用方向键微调、Ctrl+D 复制一份、F2 或右键编辑文字。参数条可以修改已选标注。移动按一次按键序列提交，复制与编辑各占一次历史，可撤销重做。选中标注仍可直接 Ctrl+C 复制截图。增加 Ctrl+Shift+Z 作为重做入口。 |
| tests/Phase3CaptureUiLayoutTests.cpp 42–111、tests/Phase2SelectionTests.cpp 13–95、CMakeLists.txt 91–118 | 添加布局不变时无需重排、跨屏位置不改变子控件布局、标注副本和历史行为的回归用例。编译注册，按现有约定不运行。 |

参考 [ShareX 标注编辑](https://getsharex.com/docs/image-editor) 与 [Flameshot 快捷键](https://flameshot.org/docs/guide/key-bindings/)。沿用本项目的 C++、Win32、Direct2D 与现有深蓝样式。最终构建 Windows x64 Release 基础版和完整版。
