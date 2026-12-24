#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>

using std::filesystem::path;

std::string readFile(std::filesystem::path path) {
  std::ostringstream ostream;
  std::ifstream file{path};
  file >> ostream.rdbuf();
  return ostream.str();
}

int main(int argc, char **argv) {
  path outPath{argc > 1 ? argv[1] : "out.hpp"};
  path basePath{argc > 2 ? argv[2] : std::filesystem::current_path()};
  std::string libName = "nas";
  std::string implMacName = "NAS_IMPLEMENTATION";
  std::string headerName = (libName + ".hpp");
  path headerPath = basePath / headerName;
  path sourcePath = basePath / (libName + ".cpp");
  path licensePath = basePath / "LICENSE";

  std::cout << "base dir : " << basePath << std::endl;

  if (!std::filesystem::exists(headerPath)) {
    std::cerr << "header file not found" << std::endl;
    return 1;
  }
  if (!std::filesystem::exists(sourcePath)) {
    std::cerr << "source file not found" << std::endl;
    return 1;
  }
  if (!std::filesystem::exists(licensePath)) {
    std::cerr << "LICENSE file not found" << std::endl;
    return 1;
  }

  std::stringstream stream;
  stream << readFile(headerPath) << '\n';

  std::string source = readFile(sourcePath);
  source =
      std::regex_replace(source,
                         std::regex{"#include\\s+\"" + headerName + "\".*\\n",
                                    std::regex::multiline},
                         "");

  stream << "#if defined(" << implMacName << ")\n"
         << source << '\n'
         << "#endif //" << "    " << implMacName << '\n';
  stream << '\n';
  stream << "/*\n" << readFile(basePath / "LICENSE") << "*/\n";

  std::ofstream out{outPath};
  stream >> out.rdbuf();

  std::cout << "saved to : " << outPath << std::endl;
  return 0;
}
