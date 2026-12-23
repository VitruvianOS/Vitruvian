# Testing {#testing}

## Running the test suite

The test suite only runs from within V\OS. It will fail if you try to run it from your cross-compile environment.

```bash
cd path/to/your/checkout # a self-hosted build
./src/tests/runsuite.sh   # as the session user; options: --system, --beapi
```
