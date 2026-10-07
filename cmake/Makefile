#   make verify    configure, build and test: release, ASan+UBSan, then TSan
#   make ci        verify, then the release build again with Clang (tools/ci/stack_ci.py
#                  runs this on every commit, with the lessons' build)
#   make probe     run the clock probe from the release build
#   make host-check  is this machine ready for the hot path? (Linux)
#   make clean     delete every preset build tree

.PHONY: verify ci probe host-check clean

verify:
	cmake --workflow --preset release
	cmake --workflow --preset asan
	cmake --workflow --preset tsan  # concurrent code (stack/core) from Module 3 on

ci: verify
	cmake --workflow --preset clang

probe: verify
	./build/release/tools/clock_probe

host-check:
	cmake --workflow --preset release
	./build/release/tools/host_check

clean:
	rm -rf build
