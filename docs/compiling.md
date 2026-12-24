# AthenaSIP - Compiling

## Dependencies

CMake 3.24 or newer (Dannan needs it), a C++20 compiler, Boost 1.92.0 exactly (headers only),
[Dannan](https://github.com/tomdionysus/dannan) 0.15.0 or a later 0.15 patch,
the stack's network layer, which also carries Boost.JSON's compiled part, OpenSSL 3.5 or newer, yaml-cpp, zlib, nghttp2, which
APNs needs because it speaks only HTTP/2, and Lua 5.4, for [scripting](scripting.md).
CMake finds nghttp2 through pkg-config.
GoogleTest is needed only for the test build.

macOS:

```
brew install cmake pkg-config openssl@3 yaml-cpp libnghttp2 lua@5.4 googletest
```

Boost must be 1.92.0: name a copy of it to CMake with `-DBoost_ROOT=`.

Debian 13:

```
apt install build-essential cmake pkg-config git curl libssl-dev libyaml-cpp-dev \
  zlib1g-dev libnghttp2-dev liblua5.4-dev libgtest-dev
```

Debian's own Boost is older. The stack's is the package `dannan-boost1.92-dev`, under
`/opt/dannan/boost-1.92.0`, where the build looks for it. `tools/ci.sh deps`, run as root, installs
all of these and builds and installs that package.

Dannan comes from the stack's apt repository (`libdannan-dev`, see [installation](installation.md)),
or is built from its repository at the tag and named to CMake:

```
tools/ci.sh dannan                 # builds it into build-ci-dannan-release
cmake --preset debug -DCMAKE_PREFIX_PATH=$PWD/build-ci-dannan-release
```

A sanitizer build needs a Dannan built with the same sanitizer (`-DDANNAN_SANITIZE=address` or
`thread`); `tools/ci.sh asan` and `tsan` build their own.

The MQTT client is Boost's own, Boost.MQTT5. The Redis client is AthenaSIP's.

## Build

```
cmake --preset debug
cmake --build build -j8
./build/athenasip --version
```

Presets are in `CMakePresets.json`:

| Preset | Build dir | What it is |
| --- | --- | --- |
| `debug` | `build` | Debug, for local work |
| `release` | `build-release` | Release |
| `tests` | `build-tests` | Debug with `ATHENA_BUILD_TESTING=ON` |
| `asan` | `build-asan` | Tests with AddressSanitizer and UndefinedBehaviourSanitizer |
| `tsan` | `build-tsan` | Tests with ThreadSanitizer |

[testing.md](testing.md) covers running the tests and when the sanitizer presets are
used. [installation.md](installation.md) covers installing a release build.

## Docker

```
docker build -t athenasip .
```

The image builds the stack's Boost and Dannan first, and runs one node with `config/config.example.yaml`.
Each release is published as [`tomcully/athenasip`](https://hub.docker.com/r/tomcully/athenasip),
tagged with its version and `latest`, for `linux/amd64`.
