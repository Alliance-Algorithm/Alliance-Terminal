#pragma once

#include "terminal_ipc/error.hpp"

namespace terminal::core {

// 复用 IPC 的错误词汇：应用层不另起一套 Error/Result，避免在边界来回转换。
using Error = link::Error;
using ErrorCode = link::ErrorCode;

template <typename T>
using Result = link::Result<T>;

using link::error_code_name;
using link::is_would_block;
using link::make_error;

} // namespace terminal::core
