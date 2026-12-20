#pragma once
namespace agi { struct Context; namespace fs { class path; } }
void RegisterStudioReference();
void OpenStudioReference(agi::Context *c, agi::fs::path const& file);
bool IsStudioReference(agi::Context *c, agi::fs::path const& file);
