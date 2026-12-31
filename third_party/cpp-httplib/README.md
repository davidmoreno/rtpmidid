# cpp-httplib

Vendored single-header copy of [yhirose/cpp-httplib](https://github.com/yhirose/cpp-httplib).
`httplib.h` contains the version (`CPPHTTPLIB_VERSION`) and the MIT license
notice; the upstream `LICENSE` file is also kept here.

Do not edit `httplib.h` by hand. To check for or install a newer release:

```sh
make check-httplib-update          # check GitHub releases (exit 1 if newer)
make update-httplib                # download and vendor the latest release
python3 scripts/update-httplib.py update --tag v0.73.0   # pin a tag
```

After updating, run the test suite (`ctest --output-on-failure`) and check the
upstream release notes for breaking changes, especially around `TaskQueue`,
`Server`, and `Response` ownership.

The `cpp-httplib update check` GitHub Actions workflow runs weekly and opens an
issue when a newer release is available.
