// Imite les déclarations d'OpenSSL, de curl et de SQLite, sans en dépendre.
#pragma once

#define CURLOPT_SSL_VERIFYPEER 64
#define SSL_VERIFY_PEER 1

const void* EVP_md5();
const void* EVP_sha256();
const void* EVP_aes_256_ecb();
int curl_easy_setopt(void* handle, int option, long value);
[[nodiscard]] int importantResult();

struct sqlite3;
struct sqlite3_stmt;
int sqlite3_exec(sqlite3* db, const char* sql, void* callback, void* data, char** error);
int sqlite3_bind_text(sqlite3_stmt* statement, int index, const char* text, int size, void* free);
