# C Web Server

A C port of the [Rust web server](https://github.com/jlanssie/rust-web-server). It listens on `127.0.0.1:8080` and handles each connection on a separate thread.

## Build

Install CMake 3.16 or newer and a C11 compiler (for example, Visual Studio with the C++ desktop development workload on Windows, or GCC/Clang on Linux or macOS). From this directory:

```shell
cmake -S . -B build
cmake --build build --config Release
```

## Usage

Run `build/Release/c-web-server.exe` on Windows with Visual Studio, or `build/c-web-server` with a single-configuration generator on Linux or macOS. Stop the server with Ctrl+C.

```shell
curl -i http://127.0.0.1:8080/example
curl -i -X POST -d "hello" http://127.0.0.1:8080/example
```

The server accepts `GET`, `POST`, `PUT`, and `DELETE` for any path. It logs the method, path (without the query string), and escaped payload, and returns `200 OK` with `OK\n`. It closes each connection after one response. Headers are limited to 16 KiB and bodies to 1 MiB; `Transfer-Encoding` and `Expect` are not supported. The socket read and write timeouts are 10 seconds. This is a minimal local server, not a production HTTP implementation.

Invalid requests receive `400`; unsupported methods receive `405` with an `Allow` header. Oversized bodies receive `413`, expectations receive `417`, oversized headers receive `431`, and transfer encoding receives `501`. Request payloads are written to the console, so avoid sending secrets.

## Tests

With Python 3 installed when configuring CMake, run:

```shell
ctest --test-dir build -C Release --output-on-failure
```

The integration tests use a separate test build on an automatically assigned local port; the normal server always uses port 8080.

## Contributing

Pull requests are welcome. For major changes, please open an issue first to discuss the proposed changes. Please update tests as appropriate.

## License

[GNU GPL 3.0](LICENSE)
