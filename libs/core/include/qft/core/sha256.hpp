#pragma once

#include <string>
#include <string_view>

namespace qft::core {

// 内容指纹：标准 SHA-256，输出 64 位小写十六进制；不依赖外部加密库。
[[nodiscard]] std::string sha256_hex(std::string_view data);

}  // namespace qft::core
