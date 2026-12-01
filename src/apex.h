#pragma once
#include <windows.h>
#include <string>

// Apex mode (MyFFB.exe --apex --settings-dir <dir>): no visible window, NDJSON on stdin/stdout.
// See docs/wheel-contract.md. The settings dir must already be set (SetSettingsDir). Never returns.
// instanceTag: test-only (--instance-tag); appended to the single-instance mutex name so the test
// harness can run next to a MyFFB that is already open. Apex never passes it.
[[noreturn]] void RunApex(HINSTANCE hi, const std::wstring& instanceTag);

// MyFFB.exe --selftest: direction-model and JSON unit tests. Returns the exit code (0 = all passed).
int RunSelfTest();
