// macOS credential store: the plaintext lives in the login keychain, which only this user can unlock.
#include <glaze/glaze.hpp>

#include <array>
#include <cstdlib>
#include <memory>

#include "core/json.hpp"
#include "mac/keychain.h"
#include "sys/creds.hpp"

namespace lyren::creds {

    namespace {
        constexpr const char *account = "credentials";
        constexpr const char *backup_account = "credentials.previous";

        Result<std::optional<std::string>> read(const char *name) {
            char *data = nullptr;
            unsigned long size = 0;
            std::array<char, 256> err{};
            const int r = lymac_keychain_get(name, &data, &size, err.data(), err.size());
            if (r < 0) {
                return std::unexpected(std::string(err.data()));
            }
            if (r == 0) {
                return std::nullopt;
            }
            std::unique_ptr<char, decltype(&std::free)> owned(data, &std::free);
            return std::string(data, size);
        }

        Result<void> write(const char *name, std::string_view bytes) {
            std::array<char, 256> err{};
            if (lymac_keychain_set(name, bytes.data(), bytes.size(), err.data(), err.size()) != 0) {
                return std::unexpected(std::string(err.data()));
            }
            return {};
        }

        Result<void> store(std::string_view plaintext, SaveMode mode) {
            if (mode == SaveMode::back_up_previous) {
                auto previous = read(account);
                if (previous && *previous) {
                    if (auto r = write(backup_account, **previous); !r) {
                        return r;
                    }
                }
            }
            return write(account, plaintext);
        }
    } // namespace

    Task<Result<Credentials>> load(Loop &) {
        auto stored = read(account);
        if (!stored) {
            co_return std::unexpected(stored.error());
        }
        co_return *stored ? from_json(**stored) : Credentials{};
    }

    Task<Result<void>> save(Loop &, std::string plaintext, SaveMode mode) {
        co_return store(plaintext, mode);
    }

    Result<void> save_sync(std::string_view plaintext) {
        return store(plaintext, SaveMode::replace);
    }

    std::string to_json(const Credentials &c) {
        return json::write(c);
    }

    Result<Credentials> from_json(std::string_view json) {
        Credentials c;
        if (glz::read<glz::opts{.error_on_unknown_keys = false}>(c, json)) {
            return std::unexpected("Invalid credential data");
        }
        return c;
    }

} // namespace lyren::creds
