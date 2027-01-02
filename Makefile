ifeq ($(OS),Windows_NT)
SHELL := cmd.exe
.SHELLFLAGS := /C
WIN_CXX ?= g++
WIN_RC ?= windres
HOST_EXE := .exe
make_directory = if not exist "$(subst /,\,$(1))" mkdir "$(subst /,\,$(1))"
run_host = $(subst /,\,$(1))
else
WIN_CXX ?= x86_64-w64-mingw32-g++
WIN_RC ?= x86_64-w64-mingw32-windres
make_directory = mkdir -p "$(1)"
run_host = ./$(1)
endif
FLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -Werror
SANITIZE_FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
TSAN_FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=thread -fno-sanitize-recover=all
FUZZ_ITERATIONS ?= 200000
TRACKER_OUT ?= dist
RADIO_OUT ?= build
LLVM_MINGW ?= build/driver-tools/llvm-mingw
TRACKER := src/tracker.cpp src/tracker.hpp src/udp_telemetry.hpp src/motion.hpp src/inertial_6dof.hpp src/sample_rate.hpp src/sensor_service.hpp src/bluetooth_address.hpp src/aap_requests.hpp src/head_pose.hpp src/yaw_drift.hpp src/battery.hpp src/radio_pipe.hpp
TRACKER_LIBS := -lbthprops -lws2_32 -ladvapi32
RADIO_HEADERS := src/usbip.hpp src/aap_requests.hpp src/sensor_service.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_link.hpp src/radio_pipe_server.hpp src/radio_pipe.hpp
CLIENT_RESOURCE := build/client-resource.o

.PHONY: all test sanitize tsan fuzz link-test fuzz-protocol radio radio-fixture radio-setup radio-manager release-binaries release installer
all: $(TRACKER_OUT)/PodMotionProbe.exe $(TRACKER_OUT)/PodMotion.exe $(TRACKER_OUT)/PodMotionRestore.exe

$(TRACKER_OUT)/PodMotionProbe.exe: src/probe.cpp $(TRACKER) build/probe-resource.o | $(TRACKER_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode src/probe.cpp src/tracker.cpp $(TRACKER_LIBS) build/probe-resource.o -o $@

CLIENT_SOURCES := src/client.cpp src/client_storage.cpp src/joystick_hotkey.cpp src/opentrack_setup.cpp src/tracker.cpp src/update_check.cpp
CLIENT_HEADERS := src/app_metadata.hpp src/backend_status.hpp src/client_theme.hpp src/client_d2d.hpp src/client_i18n.hpp src/client_config.hpp src/client_storage.hpp src/joystick_hotkey.hpp src/opentrack_setup.hpp src/calibration_session.hpp src/client_tray.hpp src/pitch_calibration.hpp src/update_check.hpp $(TRACKER)
CLIENT_LIBS := $(TRACKER_LIBS) -lgdi32 -ld2d1 -ldwrite -ldwmapi -lshell32 -lole32 -luuid -lwinmm -lhid -lwinhttp

$(TRACKER_OUT)/PodMotion.exe: $(CLIENT_SOURCES) $(CLIENT_HEADERS) $(CLIENT_RESOURCE) | $(TRACKER_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode -mwindows $(CLIENT_SOURCES) $(CLIENT_RESOURCE) $(CLIENT_LIBS) -o $@

$(TRACKER_OUT)/PodMotionRestore.exe: src/restore_tool.cpp build/restore-resource.o | $(TRACKER_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode -mwindows src/restore_tool.cpp build/restore-resource.o -ladvapi32 -lshell32 -lole32 -luuid -o $@

build/%-resource.o: resources/%.rc resources/version.rcinc resources/app.ico | build
	"$(WIN_RC)" -I resources -i $< -o $@

build/client-resource.o: resources/app.manifest
build/restore-resource.o: resources/restore.manifest

test: build/motion_test$(HOST_EXE) build/radio_test$(HOST_EXE) link-test
	$(call run_host,build/motion_test$(HOST_EXE))
	$(call run_host,build/radio_test$(HOST_EXE))

link-test: build/link_test$(HOST_EXE)
	$(call run_host,build/link_test$(HOST_EXE))

sanitize: build/motion_test_asan$(HOST_EXE) build/radio_test_asan$(HOST_EXE) build/link_test_asan$(HOST_EXE)
	$(call run_host,build/motion_test_asan$(HOST_EXE))
	$(call run_host,build/radio_test_asan$(HOST_EXE))
	$(call run_host,build/link_test_asan$(HOST_EXE))

tsan: build/link_test_tsan$(HOST_EXE)
	$(call run_host,build/link_test_tsan$(HOST_EXE))

fuzz: build/fuzz_test_asan$(HOST_EXE)
	$(call run_host,build/fuzz_test_asan$(HOST_EXE)) $(FUZZ_ITERATIONS)

fuzz-protocol: build/fuzz_protocol$(HOST_EXE)
	$(call run_host,build/fuzz_protocol$(HOST_EXE)) -runs=25000 -max_len=4096

radio: $(RADIO_OUT)/PodMotionRadio.exe

radio-fixture: build/radio_fixture.exe

ifeq ($(OS),Windows_NT)
.PHONY: windows-test
windows-test: test radio-fixture build/client_persistence_test.exe
	build\client_persistence_test.exe
	build\radio_fixture.exe --check-telemetry
	powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File tests\setup_rollback_test.ps1
endif

radio-setup: $(RADIO_OUT)/PodMotionRadioSetup.exe

radio-manager: $(RADIO_OUT)/PodMotionRadioService.exe

release-binaries: all radio radio-setup radio-manager

release:
	$(MAKE) -B "WIN_CXX=$(LLVM_MINGW)/bin/x86_64-w64-mingw32-clang++.exe" "WIN_RC=$(LLVM_MINGW)/bin/x86_64-w64-mingw32-windres.exe" TRACKER_OUT=build/release-win64 RADIO_OUT=build/release-win64 release-binaries
	powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File Package-PodMotion.ps1 -ToolchainDirectory "$(LLVM_MINGW)" $(if $(BUILD_INSTALLER),-BuildInstaller)

installer:
	$(MAKE) release BUILD_INSTALLER=1

$(RADIO_OUT)/PodMotionRadio.exe: src/radio.cpp src/adapter_quirks.hpp src/radio_trace.hpp $(RADIO_HEADERS) build/radio-resource.o | $(RADIO_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode src/radio.cpp -lws2_32 -lwinusb -ladvapi32 -liphlpapi build/radio-resource.o -o $@

build/radio_fixture.exe: tests/radio_fixture.cpp $(TRACKER) $(RADIO_HEADERS) | build
	"$(WIN_CXX)" $(FLAGS) -DPODMOTION_TEST_RELAY=1 -static -s tests/radio_fixture.cpp src/tracker.cpp $(TRACKER_LIBS) -o $@

build/client_persistence_test.exe: tests/client_persistence_test.cpp src/client_storage.cpp src/opentrack_setup.cpp src/client_storage.hpp src/opentrack_setup.hpp src/client_config.hpp src/bluetooth_address.hpp src/sensor_service.hpp src/udp_telemetry.hpp | build
	"$(WIN_CXX)" $(FLAGS) -static -s tests/client_persistence_test.cpp src/client_storage.cpp src/opentrack_setup.cpp -lshell32 -lole32 -luuid -ladvapi32 -o $@

$(RADIO_OUT)/PodMotionRadioSetup.exe: src/radio_setup.cpp src/adapter_quirks.hpp build/setup-resource.o | $(RADIO_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode src/radio_setup.cpp -lsetupapi -lcfgmgr32 -ladvapi32 build/setup-resource.o -o $@

$(RADIO_OUT)/PodMotionRadioService.exe: src/radio_manager.cpp src/adapter_quirks.hpp src/backend_status.hpp src/radio_pipe.hpp build/service-resource.o | $(RADIO_OUT)
	"$(WIN_CXX)" $(FLAGS) -static -s -municode src/radio_manager.cpp build/service-resource.o -lsetupapi -lcfgmgr32 -ladvapi32 -o $@

build/radio_test$(HOST_EXE): tests/radio_test.cpp src/adapter_quirks.hpp src/aap_requests.hpp src/motion.hpp src/sensor_service.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_trace.hpp | build
	"$(CXX)" $(FLAGS) $(CXXFLAGS) tests/radio_test.cpp -o $@

build/motion_test$(HOST_EXE): tests/motion_test.cpp src/motion.hpp src/inertial_6dof.hpp src/sample_rate.hpp src/head_pose.hpp src/yaw_drift.hpp src/pitch_calibration.hpp src/battery.hpp src/bluetooth_address.hpp src/sensor_service.hpp src/udp_telemetry.hpp src/app_metadata.hpp src/backend_status.hpp src/client_config.hpp src/client_i18n.hpp | build
	"$(CXX)" $(FLAGS) $(CXXFLAGS) tests/motion_test.cpp -o $@

build/link_test$(HOST_EXE): tests/link_test.cpp src/adapter_quirks.hpp src/aap_requests.hpp src/motion.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_link.hpp | build
	"$(CXX)" $(FLAGS) $(CXXFLAGS) -pthread $< -o $@

build/radio_test_asan$(HOST_EXE): tests/radio_test.cpp src/adapter_quirks.hpp src/aap_requests.hpp src/motion.hpp src/sensor_service.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_trace.hpp | build
	"$(CXX)" $(SANITIZE_FLAGS) $(CXXFLAGS) tests/radio_test.cpp -o $@

build/motion_test_asan$(HOST_EXE): tests/motion_test.cpp src/motion.hpp src/inertial_6dof.hpp src/sample_rate.hpp src/head_pose.hpp src/yaw_drift.hpp src/pitch_calibration.hpp src/battery.hpp src/bluetooth_address.hpp src/sensor_service.hpp src/udp_telemetry.hpp src/app_metadata.hpp src/backend_status.hpp src/client_config.hpp src/client_i18n.hpp | build
	"$(CXX)" $(SANITIZE_FLAGS) $(CXXFLAGS) tests/motion_test.cpp -o $@

build/link_test_asan$(HOST_EXE): tests/link_test.cpp src/adapter_quirks.hpp src/aap_requests.hpp src/motion.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_link.hpp | build
	"$(CXX)" $(SANITIZE_FLAGS) $(CXXFLAGS) -pthread $< -o $@

build/link_test_tsan$(HOST_EXE): tests/link_test.cpp src/adapter_quirks.hpp src/aap_requests.hpp src/motion.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp src/radio_link.hpp | build
	"$(CXX)" $(TSAN_FLAGS) $(CXXFLAGS) -pthread $< -o $@

build/fuzz_test_asan$(HOST_EXE): tests/fuzz_test.cpp src/aap_requests.hpp src/motion.hpp src/inertial_6dof.hpp src/sample_rate.hpp src/sensor_service.hpp src/battery.hpp src/head_pose.hpp src/udp_telemetry.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp | build
	"$(CXX)" $(SANITIZE_FLAGS) $(CXXFLAGS) $< -o $@

build/fuzz_protocol$(HOST_EXE): tests/fuzz_protocol.cpp src/aap_requests.hpp src/motion.hpp src/sensor_service.hpp src/battery.hpp src/usbip.hpp src/radio_aap.hpp src/radio_hci.hpp | build
	"$(CXX)" $(FLAGS) $(CXXFLAGS) -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all $< -o $@

$(sort build dist $(RADIO_OUT) $(TRACKER_OUT)):
	$(call make_directory,$@)

.PHONY: clean
clean:
ifeq ($(OS),Windows_NT)
	if exist build rmdir /S /Q build
	if exist dist rmdir /S /Q dist
else
	rm -rf -- build dist
endif
