#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

std::string readFile(std::filesystem::path path) {
  std::ostringstream ostream;
  std::ifstream file{path};
  file >> ostream.rdbuf();
  return ostream.str();
}

int main() {
  std::string libName = "nas";
  std::string implMacName = "NAS_IMPLEMENTATION";
  std::filesystem::path basePath{"./"};
  std::string header = readFile(basePath / (libName + ".hpp"));
  std::string source = readFile(basePath / (libName + ".cpp"));

  std::stringstream stream;
  stream << header << '\n';
  stream << "#if defined(" << implMacName << ")\n"
         << source << '\n'
         << "#endif //" << "    " << implMacName << '\n';

  std::ofstream out{basePath / "out.hpp"};
  stream >> out.rdbuf();
  return 0;
}
