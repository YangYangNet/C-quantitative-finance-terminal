#include <qft/core/config.hpp>
#include <qft/core/result.hpp>
#include <qft/core/version.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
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
            << "  qft-cli config init  [--file <path>] [--force]\n";
}

// 返回 nullopt 表示"未指定 --file"；返回 path{} 表示"--file 出现但没有值"（调用方报错）。
std::optional<std::filesystem::path> option_file(const std::vector<std::string>& args) {
  for (std::size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--file" || args[i] == "-f") {
      if (i + 1 >= args.size() || args[i + 1].starts_with("--")) return std::filesystem::path{};
      return std::filesystem::path{args[i + 1]};
    }
  }
  return std::nullopt;
}

bool has_flag(const std::vector<std::string>& args, std::string_view flag) {
  return std::find(args.begin(), args.end(), flag) != args.end();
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
    const auto file_option = option_file(args);
    if (file_option && file_option->empty()) {
      std::cerr << "--file 缺少路径\n";
      return 2;
    }
    const auto path = file_option.value_or(std::filesystem::path{kDefaultConfigPath});
    if (args[1] == "init") {
      const bool force = has_flag(args, "--force");
      std::error_code ec;
      if (std::filesystem::exists(path, ec) && !force) {
        std::cerr << "配置已存在：" << path.string()
                  << "。如确需覆盖，请加 --force。\n";
        return 1;
      }
      std::filesystem::create_directories(path.parent_path(), ec);
      if (ec) {
        std::cerr << "无法创建目录 " << path.parent_path().string() << "\n";
        return 1;
      }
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
