# Fuzz tests

Two [libFuzzer](https://llvm.org/docs/LibFuzzer.html) targets feed Reflekt inputs nobody would
write by hand, built with AddressSanitizer and UndefinedBehaviorSanitizer. CI runs each for two
minutes on every push (the `fuzz` job), and keeps what it learns for the next run.

| Target | What it checks |
| --- | --- |
| `fuzz_scene` | Any bytes given to the scene loader (a preset someone shared, a damaged file) never crash it or read out of bounds. A scene that loads also validates, summarises and saves without trouble, and what it saves loads again. |
| `fuzz_command_tokens` | A post-process command keeps the arguments its template gives it, whatever the scene name, extension or paths filled into it. Windows' own rules split the command line, and the values must stay inside the argument they were put in. |

## Running them on Linux

Needs Clang with libFuzzer (`clang` and `libclang-rt-18-dev` on Ubuntu 24.04) and the Linux
FFmpeg 8.1 shared build in `third_party/ffmpeg` (see the `fuzz` job in `.github/workflows/ci.yml`).

```sh
cmake -S . -B build-fuzz -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DREFLEKT_FUZZ=ON \
  -DREFLEKT_BUILD_STUDIO=OFF -DREFLEKT_BUILD_PREMIERE=OFF -DREFLEKT_BUILD_CLI=OFF
cmake --build build-fuzz --target fuzz_scene fuzz_command_tokens
export LD_LIBRARY_PATH=$PWD/third_party/ffmpeg/lib
mkdir -p corpus/scene corpus/command_tokens
./build-fuzz/bin/fuzz_scene -max_total_time=600 corpus/scene library tests/fuzz/regressions/scene
./build-fuzz/bin/fuzz_command_tokens -max_total_time=600 corpus/command_tokens \
  tests/fuzz/seeds/command_tokens tests/fuzz/regressions/command_tokens
```

## When one fails

It prints what went wrong and writes the input to a `crash-…` file (in CI, the `fuzz-crashes`
artifact). Run the target on that file alone to see it again, and `-minimize_crash=1` shrinks it.
Once it's fixed, add the input to `tests/fuzz/regressions/<target>/` under a name that says what
it was, and add a plain test for the case in `tests/`, so the normal test run covers it too.

`fuzz_command_tokens` reads its input as the template and then the scene name, extension,
output path and duration, separated by NUL bytes.
