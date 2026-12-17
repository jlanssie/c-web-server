# C Web Server

A C port of the [Rust web server](https://github.com/jlanssie/rust-web-server). It listens on `127.0.0.1:8080` and handles each connection on a separate thread.

## Build

Compile with GCC. 

```shell
gcc -o src/main src/main.c
```

## Usage

Run the compiled `main` file. 

```shell
./scr/main
```

The server accepts `GET`, `POST`, `PUT`, and `DELETE` for any path. It logs the method, path (without the query string), and escaped payload, and returns `200 OK` with `OK\n`. It closes each connection after one response. Headers are limited to 16 KiB and bodies to 1 MiB; `Transfer-Encoding` and `Expect` are not supported. The socket read and write timeouts are 10 seconds. This is a minimal local server, not a production HTTP implementation.

Invalid requests receive `400`; unsupported methods receive `405` with an `Allow` header. Oversized bodies receive `413`, expectations receive `417`, oversized headers receive `431`, and transfer encoding receives `501`. Request payloads are written to the console, so avoid sending secrets.

The integration tests use a separate test build on an automatically assigned local port; the normal server always uses port 8080.

## Contributing

Pull requests are welcome. For major changes, please open an issue first to discuss the proposed changes. Please update tests as appropriate.

## License

[GNU GPL 3.0](https://www.gnu.org/licenses/gpl-3.0.en.html)
