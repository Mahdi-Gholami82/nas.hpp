#include <string>
#include <vector>
namespace nas {

struct Command {
  Command();
  Command(std::vector<std::string> array);
  std::vector<std::string> array = {};

  template <typename... Args>
    requires(std::constructible_from<std::string, Args &&> && ...)
  void append(Args &&...values);

  void append(std::initializer_list<std::string> values);
  void append(std::vector<std::string> &iterable);

  Command &operator+=(const Command &other);

  Command operator+(const Command &other);

  std::string join();
};

} // namespace nas
