## Summary

Describe the problem solved or improvement introduced by this pull request.

## Safety & Quality Checklist

- [ ] **Signed Driver Model Preserved**: Zero unsigned kernel drivers introduced; works with Secure Boot `ON` and TestSigning `OFF`.
- [ ] **Compiler Warnings Clean**: Builds with zero warnings under `-std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror`.
- [ ] **Tests Verified**: `make test` (and `make sanitize` / `windows-test` where applicable) pass locally.
- [ ] **Privacy Redaction**: No personal Bluetooth MAC addresses, serial numbers, or private device names appear in code, tests, or logs.
- [ ] **License & Inbound Grant**: I confirm this contribution is my original work (free of unapproved third-party copyleft code) and agree to the [Contributor License Grant in CONTRIBUTING.md](../CONTRIBUTING.md#contributor-license-grant-inbound-dual-licensing).

## Hardware Validation (if touching radio, setup, or client IPC)

- Adapter VID:PID & OEM driver tested (or `N/A — offline protocol/UI change`):
- AirPods model & AAP service ID tested:
- OEM Bluetooth restore / rollback verified:
