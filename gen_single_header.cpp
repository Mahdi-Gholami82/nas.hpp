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

  std::stringstream stream;
  stream << readFile(basePath / (libName + ".hpp")) << '\n';
  stream << "#if defined(" << implMacName << ")\n"
         << readFile(basePath / (libName + ".cpp")) << '\n'
         << "#endif //" << "    " << implMacName << '\n';

  stream << '\n';

  stream << "/*\n" << readFile(basePath / "LICENSE") << "*/\n";

  std::ofstream out{basePath / "out2.hpp"};
  stream >> out.rdbuf();
  return 0;
}
