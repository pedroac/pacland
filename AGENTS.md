# AGENTS.md

For AI agents and people working in pacland. The rules for all the pac tools are in
[pacommon/AGENTS.md](https://github.com/pedroac/pacommon/blob/main/AGENTS.md); read it first, then [the principles](https://github.com/pedroac/pacommon/blob/main/PRINCIPLES.md).

```
make        # build; there must be no warnings
make test   # unit tests, no display needed
make install DESTDIR=/tmp/root PREFIX=/usr   # try the install in a scratch folder
```

- Before writing code against a library or protocol, read [pacommon/docs/apis.md](https://github.com/pedroac/pacommon/blob/main/docs/apis.md)
  and the headers of the installed version.
- Shared code is in `../pacommon`; change it there, and run this tool's tests afterwards.
- Keep README.md lean and true: update it, the example `pacland.conf` and `docs/` with the change.
- Say what you tested and where. Do not commit or push unless asked.
