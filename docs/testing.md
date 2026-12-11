# Test architecture

Use [doctest](https://github.com/doctest/doctest) for new C++ unit tests
and progressively migrate existing CHECK macros and custom runners. Keep CTest
as the orchestration layer. Integration routes, disc-backed parity, allocation
measurement, GPU conformance, emulator lockstep and release checks are domain
fixtures and must remain independent from the assertion framework.

Enable the initial suite:

```sh
cmake --preset linux-x64 -DBOF3_DOCTEST=ON
cmake --build --preset linux-x64 --target core_doctest
ctest --preset linux-x64 -R core_doctest --output-on-failure
```

The dependency is pinned when fetched, and a local doctest package can be used
instead. Default offline configurations retain existing tests; enable this
option in CI before making the migration mandatory.

Migration order: core pure functions, PSX codecs and memory mapping, snapshot
fault injection, overlay interaction and layout, then game fixtures. Preserve
existing integration coverage and report individual test cases. Keep tests and
test-only dependencies out of shipped game binaries and original PS1 builds.
For historical C89 or constrained console builds, keep small C ABI probes and
hardware/emulator route tests rather than introducing a C++ test runtime.
