// Copyright (c) 2014, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#import <Cocoa/Cocoa.h>
#include <wx/stc/stc.h>
#include <wx/private/textinput.h>

#if !wxCHECK_VERSION(3, 3, 4)
#error This build requires native wxSTC composition support.
#endif

// Provided by the matching wxWidgets Cocoa patch.
void wxOSXEnablePinyinBacktrack(NSView*);

namespace osx { namespace ime {
void inject(wxStyledTextCtrl *ctrl) {
    // wxSTC manages tentative text using its own undo history. Let the
    // original Cocoa view handle UTF-16 ranges and consume handled keys.
    ctrl->SetUndoCollection(true);
    ctrl->SetIMEInteraction(wxSTC_IME_INLINE);
    wxOSXEnablePinyinBacktrack(ctrl->GetHandle());
}

void invalidate(wxStyledTextCtrl *) {
    // SCI_SETTEXT cancels the native composition before replacing a line.
}

// During SCN_MODIFIED the marked length may still be zero while wxSTC
// is inserting the tentative characters. The composition flag spans the
// entire insertion and rollback, and is cleared before the final result.
bool is_preedit(wxStyledTextCtrl *ctrl) {
    auto client = wxFindTextInputClient(ctrl);
    return client && client->HasActiveComposition();
}

// Explicit recovery for an unfinished Chinese phrase. An apparent suffix
// could be intentional, so never infer a deletion from arrow counts or
// the pronunciation of a candidate. Only the *current marked range* can
// be replaced, and only in response to the user's dedicated command.
static bool accept_han_prefix(wxStyledTextCtrl *ctrl, NSString *source) {
    if (![source isEqualToString:@"com.apple.inputmethod.SCIM.ITABC"] ||
        ctrl->GetReadOnly()) return false;
    auto client = wxFindTextInputClient(ctrl);
    if (!client || !client->HasMarkedText()) return false;
    id<NSTextInputClient> view = (id<NSTextInputClient>)ctrl->GetHandle();
    NSRange mark = [view markedRange], sel = [view selectedRange];
    if (mark.location == NSNotFound || !mark.length ||
        sel.location == NSNotFound || sel.location < mark.location ||
        NSMaxRange(sel) > NSMaxRange(mark)) return false;
    NSRange actual = NSMakeRange(NSNotFound, 0);
    NSString *text = [[view attributedSubstringForProposedRange:mark
                                                   actualRange:&actual] string];
    if (!text || !NSEqualRanges(mark, actual)) return false;
    NSRange han = [text rangeOfString:@"^\\p{Han}+(?=[a-z]+\\z)"
                             options:NSRegularExpressionSearch];
    if (han.location != 0 || han.length == 0) return false;
    NSString *chosen = [text substringWithRange:han];
    // wxSTC rolls back the entire tentative transaction before inserting
    // the confirmed text. Never apply a byte count as a UTF-16 range.
    if (!client->InsertText(wxString::FromUTF8([chosen UTF8String]),
                            wxTextInputClient::NoPosition, 0)) return false;
    wxResetTextInput(ctrl);
    return true;
}

// A second plain Left at the first Japanese clause can start a new
// replacement over already committed text. The selection may cover the
// entire first clause. Compare Cocoa positions in UTF-16, not UTF-8.
static bool at_composition_edge(id<NSTextInputClient> view, NSString *source, int key) {
    if (![source isEqualToString:@"com.apple.inputmethod.Japanese"] &&
        !([source hasPrefix:@"com.apple.inputmethod.Kotoeri."] &&
          [source hasSuffix:@".Japanese"])) return false;
    const NSRange mark = [view markedRange], sel = [view selectedRange];
    if (!mark.length || mark.location == NSNotFound ||
        sel.location == NSNotFound || sel.location < mark.location ||
        sel.location - mark.location > mark.length ||
        sel.length > mark.length - (sel.location - mark.location)) return false;
    if (key == WXK_LEFT)
        return mark.location > 0 && sel.location == mark.location;
    return key == WXK_RIGHT && sel.location - mark.location == mark.length;
}

bool process_key_event(wxStyledTextCtrl *ctrl, wxKeyEvent &event) {
    if (event.GetEventType() != wxEVT_CHAR_HOOK || !ctrl->HasFocus())
        return false;
    id<NSTextInputClient> view = (id<NSTextInputClient>)ctrl->GetHandle();
    if (![view hasMarkedText]) return false;
    if (event.GetModifiers() == wxMOD_NONE &&
        (event.GetKeyCode() == WXK_LEFT || event.GetKeyCode() == WXK_RIGHT) &&
        at_composition_edge(view, [[ctrl->GetHandle() inputContext] selectedKeyboardInputSource],
                            event.GetKeyCode())) {
        // Consume before DoAllowNextEvent(), leaving the IME transaction
        // intact. Moving within the marked clauses stays native.
        event.Skip(false);
        return true;
    }
    if (event.GetKeyCode() == WXK_RETURN && event.GetModifiers() == wxMOD_CMD &&
        accept_han_prefix(ctrl, [[ctrl->GetHandle() inputContext] selectedKeyboardInputSource])) {
        event.Skip(false);
        return true;
    }
    if (event.CmdDown() || event.RawControlDown()) return false;
    // Keep parent subtitle shortcuts out of the way without swallowing
    // the native key event needed by the input method.
    event.DoAllowNextEvent();
    event.Skip(false);
    return true;
}
} }
