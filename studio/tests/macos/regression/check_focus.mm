// Inspect only the edit view in the isolated test window. The app need not be
// frontmost, so NSApplication.keyWindow can legitimately be nil.
#import <Cocoa/Cocoa.h>
bool StudioEditorIsFirstResponder(void *handle) {
    NSView *view = (NSView *)handle;
    if ([view isKindOfClass:[NSScrollView class]])
        view = [(NSScrollView *)view documentView];
    return view && view.window && view.window.firstResponder == view;
}
