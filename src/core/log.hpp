#pragma once
#include <cstdint>
#include <format>
#include <string_view>

namespace lyren::log {

    enum class Level : uint8_t {
        debug,
        info,
        warn,
        error
    };
    inline Level min_level = Level::info;

    void write(Level level, std::string_view msg);

    // Where a log call came from, as a default argument. Stands in for std::source_location, whose data GCC on macOS
    // places under assembler-local labels that the linker can drop with a coalesced neighbour.
    struct Origin {
        const char *function = "";
        const char *file = "";
        uint32_t line_number = 0;

        static constexpr Origin current(const char *function = __builtin_FUNCTION(), const char *file = __builtin_FILE(), uint32_t line = __builtin_LINE()) {
            return {function, file, line};
        }
        constexpr const char *function_name() const {
            return function;
        }
        constexpr const char *file_name() const {
            return file;
        }
        constexpr uint32_t line() const {
            return line_number;
        }
    };

    template <class... A>
    void debug(std::format_string<A...> f, A &&...a) {
        if (min_level <= Level::debug) {
            write(Level::debug, std::format(f, std::forward<A>(a)...));
        }
    }
    template <class... A>
    void info(std::format_string<A...> f, A &&...a) {
        if (min_level <= Level::info) {
            write(Level::info, std::format(f, std::forward<A>(a)...));
        }
    }
    template <class... A>
    void warn(std::format_string<A...> f, A &&...a) {
        write(Level::warn, std::format(f, std::forward<A>(a)...));
    }
    template <class... A>
    void error(std::format_string<A...> f, A &&...a) {
        write(Level::error, std::format(f, std::forward<A>(a)...));
    }

} // namespace lyren::log
