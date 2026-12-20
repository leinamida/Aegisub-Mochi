#pragma once
class wxWindow;
namespace agi { struct Context; }
wxWindow *CreateStudioTools(wxWindow *parent, agi::Context *c);
void RegisterStudioTools();
