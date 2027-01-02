# Commercial Dual-Licensing · 商业双许可说明

PodMotion is dual-licensed by the copyright holder ([BourbonJin](https://github.com/BourbonJin)):

1. **Open-Source License (`GPL-3.0-only`)**: Free to use, inspect, modify, and redistribute under the terms of the [GNU General Public License v3.0 only](LICENSE) (effective `v0.3.8+`).
2. **Commercial License**: Available for organizations and developers who need to integrate PodMotion into proprietary / closed-source products without `GPL-3.0-only` copyleft obligations.

---

## When You Do NOT Need a Commercial License（无需商业授权的场景）

- **Personal & Community Use**: Downloading, running, or modifying PodMotion for personal flight/racing simulation, streaming, research, or hobbies is completely free under `GPL-3.0-only`.
- **GPL-3.0-Compatible Open-Source Projects**: Distributing derivatives that release complete corresponding source code under `GPL-3.0-only`.
- **Independent Localhost UDP Consumers**: Standalone third-party software installed separately by the end user (such as OpenTrack, DCS World, MSFS, DAW spatial audio plugins, or user scripts) that merely reads standard localhost UDP packets (`127.0.0.1:4242` binary or `127.0.0.1:4243` JSON) over a normal socket is **not** subject to `GPL-3.0` copyleft.

---

## When You DO Need a Commercial License（需要获取商业授权的场景）

A commercial license is required if you wish to distribute any closed-source / proprietary product, installer, SDK, or hardware companion bundle that:

- Embeds, links, statically/dynamically wraps, or ports PodMotion source code or compiled binaries (`PodMotion.exe`, `PodMotionRadio.exe`, `PodMotionRadioService.exe`, `PodMotionRadioSetup.exe`, or `Setup-PodMotionRadio.ps1`);
- Bundles the PodMotion background Bluetooth USB/IP multiplexer as a sidecar helper service inside a proprietary installer or commercial software package without releasing the combined product under `GPL-3.0-only`;
- Ports PodMotion's Apple AAP (`PSM 0x1001`) / `RemoteHID (0x0800)` decoders, adapter quirk handlers (MediaTek/Intel/Realtek), or pose/drift-compensation algorithms into proprietary software.

### Typical Commercial Use Cases（典型商业集成场景）

- **VTuber / Virtual Streaming Software**: Camera-free, low-latency head tracking using standard AirPods on Windows 10/11.
- **Spatial Audio / DAW Plugins & Audio Hardware**: Head-tracked binaural monitoring and mixing tools.
- **Ergonomics & Posture Monitoring Apps**: Real-time head-tilt / neck-posture reminders for Windows desktop users.
- **Commercial Simulators & Interactive Installations**: Proprietary flight/driving simulator cockpits and exhibition rigs.

---

## Licensing Options & Inquiries（授权方式与联系）

Available commercial arrangements include:

- **Per-Product Commercial Distribution License**: Right to embed or bundle PodMotion components inside a named proprietary product line.
- **Custom Integration & Adapter Support**: Optional engineering assistance for custom telemetry schemas, headless OEM integration, or specific Bluetooth controller certification.

To inquire about commercial licensing, please contact the copyright holder via:

- **Afdian Direct Message (中文 / EN)**: `https://afdian.com/a/b0urbon`
- **GitHub Profile**: `https://github.com/BourbonJin`

Please include a brief overview of your product, target platform, distribution model, and estimated volume.
