## NAS

this is a cross platform library for running child processes.

if you want to use this as an stb style single header library you have to compile and run `gen_single_header.cpp`, which will generate `out.hpp`.

```sh
g++ gen_single_header.cpp -o out
```

> you may want to rename the generated file to something else.

### Minimal example

```cpp
#define NAS_IMPLEMENTATION
#include "nas.hpp"

using namespace nas_common_stripped;

int main() {
  Command command{"echo", "hello", "world"};
  logger.info("running command : \"{}\"", command.join());
  ProcessResult result = command.run();
  logger.info("process exited with code : {}", result.exitStatus);
  return 0;
}
```

#### Linux (GCC)

```sh
g++ -std=c++23 main.cpp -o out
```

#### Windows (MinGW)

```sh
g++ -std=c++23 main.cpp -o out -static -lstdc++exp -lrpcrt4
```
