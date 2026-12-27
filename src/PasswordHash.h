#pragma once
#include <string>

// 码主改进 E5：SHA-256 加盐密码存储（纯 C++ 实现，无 OpenSSL 依赖）
// 存储格式：data/password.txt 中一行 "salt:hash"
// hash = SHA-256(salt + ":" + 4 位密码)，文件中绝不保存明文密码

// 标准 SHA-256，返回 64 位小写十六进制字符串
std::string sha256Hex(const std::string& data);

// 生成 16 字节随机盐（32 位十六进制字符串）
std::string makeSalt();

// 计算加盐哈希：SHA-256(salt + ":" + pin)
std::string hashPin(const std::string& salt, const std::string& pin);

// 从文件读取 "salt:hash"，成功返回 true
bool loadCredentialFile(const std::string& path, std::string& salt, std::string& hash);

// 把 "salt:hash" 写入文件，成功返回 true
bool saveCredentialFile(const std::string& path, const std::string& salt, const std::string& hash);
