#include <qft/core/config.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::string_view kDefaultConfigPath = "config/config.toml";

void print_usage() {
  std::cout << "qft-cli " << qft::core::kVersion << "\n"
            << "用法:\n"
            << "  qft-cli --version\n"
            << "  qft-cli config check [--file <path>]\n"
            << "  qft-cli config init  [--file <path>]\n";
}

std::filesystem::path option_file(const std::vector<std::string>& args) {
  for (std::size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] == "--file" || args[i] == "-f") return args[i + 1];
  }
  return std::filesystem::path{kDefaultConfigPath};
}

}  // namespace

int main(int argc, char* argv[]) {
  const std::vector<std::string> args(argv + 1, argv + argc);

  if (args.empty() || args[0] == "--help" || args[0] == "-h") {
    print_usage();
    return 0;
  }
  if (args[0] == "--version" || args[0] == "-v") {
    std::cout << "qft-cli " << qft::core::kVersion << " (" << qft::core::kBuildLabel << ")\n";
    return 0;
  }

  if (args[0] == "config") {
    if (args.size() < 2) {
      print_usage();
      return 2;
    }
    const auto path = option_file(args);
    if (args[1] == "init") {
      std::error_code ec;
      std::filesystem::create_directories(path.parent_path(), ec);
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      if (!out) {
        std::cerr << "无法写入 " << path.string() << "\n";
        return 1;
      }
      out << qft::core::default_config_toml();
      std::cout << "已生成 " << path.string() << "\n";
      return 0;
    }
    if (args[1] == "check") {
      const auto result = qft::core::load_config(path);
      if (result) {
        std::cout << "配置有效：" << path.string() << "\n";
        return 0;
      }
      const auto& error = result.error();
      std::cerr << "配置无效（错误码 " << static_cast<int>(error.code) << "）：" << error.message
                << "\n";
      return 1;
    }
  }

  print_usage();
  return 2;
}
