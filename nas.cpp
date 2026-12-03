#include "nas.hpp"
#include <ranges>

namespace nas {
// ******************
// Command
// ******************
Command::Command() {}
Command::Command(std::vector<std::string> array) : array(std::move(array)) {}

template <typename... Args>
  requires(std::constructible_from<std::string, Args &&> && ...)
void Command::append(Args &&...values) {
  (array.push_back(std::forward<Args>(values)), ...);
}

void Command::append(std::initializer_list<std::string> values) {
  array.insert(array.end(), values.begin(), values.end());
}

void Command::append(std::vector<std::string> &iterable) {
  array.insert(array.end(), iterable.begin(), iterable.end());
}

Command &Command::operator+=(const Command &other) {
  if (this == &other) {
    auto copy = array;
    array.insert(array.end(), copy.begin(), copy.end());
  } else {
    array.insert(array.end(), other.array.begin(), other.array.end());
  }

  return *this;
}

Command Command::operator+(const Command &other) {
  Command result = *this;
  result += other;
  return result;
}

std::string Command::join() {
  return array | std::views::join_with(' ') | std::ranges::to<std::string>();
}
} // namespace nas
