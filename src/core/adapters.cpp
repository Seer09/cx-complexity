#include "adapters.hpp"

#include "../models/models.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cx::detail {
namespace {

constexpr double kLog2 = 0.69314718055994530942;
constexpr std::size_t kImagePixelLimit = 100000000;

bool ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

bool ascii_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

bool ascii_alpha(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool ascii_alnum(unsigned char c) {
    return ascii_alpha(c) || ascii_digit(c);
}

bool ascii_hex(unsigned char c) {
    return ascii_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower_copy(std::string_view text) {
    std::string result(text);
    for (char& c : result) {
        c = ascii_lower(c);
    }
    return result;
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() &&
           text.substr(text.size() - suffix.size()) == suffix;
}

double entropy_from_counts(const std::map<std::string, std::uint64_t>& counts,
                           std::uint64_t total) {
    if (total == 0) {
        return 0.0;
    }
    double bits = 0.0;
    for (const auto& item : counts) {
        const double p = static_cast<double>(item.second) / static_cast<double>(total);
        bits -= p * std::log(p) / kLog2;
    }
    return std::max(0.0, bits);
}

double entropy_from_values(const std::vector<std::uint8_t>& values) {
    std::array<std::uint64_t, 256> counts{};
    for (std::uint8_t value : values) {
        ++counts[value];
    }
    double bits = 0.0;
    const double total = static_cast<double>(values.size());
    for (std::uint64_t count : counts) {
        if (count == 0) {
            continue;
        }
        const double p = static_cast<double>(count) / total;
        bits -= p * std::log(p) / kLog2;
    }
    return std::max(0.0, bits);
}

void add_measure(Report& report,
                 std::string id,
                 std::string family,
                 double value,
                 std::string unit,
                 std::string evidence,
                 std::string model) {
    report.measures.push_back(
        Measure{std::move(id), std::move(family), value, std::move(unit),
                std::move(evidence), std::move(model)});
}

void add_warning(Report& report, std::string warning) {
    if (std::find(report.warnings.begin(), report.warnings.end(), warning) ==
        report.warnings.end()) {
        report.warnings.push_back(std::move(warning));
    }
}

struct Utf8Stats {
    bool valid = true;
    std::size_t codepoints = 0;
};

Utf8Stats utf8_stats(std::span<const std::uint8_t> data) {
    Utf8Stats stats;
    std::size_t i = 0;
    while (i < data.size()) {
        const std::uint8_t c = data[i];
        if (c < 0x80) {
            ++stats.codepoints;
            ++i;
            continue;
        }

        std::size_t extra = 0;
        std::uint32_t minimum = 0;
        std::uint32_t value = 0;
        if (c >= 0xC2 && c <= 0xDF) {
            extra = 1;
            minimum = 0x80;
            value = c & 0x1Fu;
        } else if (c >= 0xE0 && c <= 0xEF) {
            extra = 2;
            minimum = 0x800;
            value = c & 0x0Fu;
        } else if (c >= 0xF0 && c <= 0xF4) {
            extra = 3;
            minimum = 0x10000;
            value = c & 0x07u;
        } else {
            stats.valid = false;
            return stats;
        }

        if (i + extra >= data.size()) {
            stats.valid = false;
            return stats;
        }
        for (std::size_t k = 1; k <= extra; ++k) {
            const std::uint8_t continuation = data[i + k];
            if ((continuation & 0xC0u) != 0x80u) {
                stats.valid = false;
                return stats;
            }
            value = (value << 6) | (continuation & 0x3Fu);
        }
        if (value < minimum || value > 0x10FFFFu ||
            (value >= 0xD800u && value <= 0xDFFFu)) {
            stats.valid = false;
            return stats;
        }
        ++stats.codepoints;
        i += extra + 1;
    }
    return stats;
}

bool plausible_text(std::span<const std::uint8_t> data) {
    if (data.empty()) {
        return false;
    }
    for (std::uint8_t c : data) {
        if (c == 0) {
            return false;
        }
    }
    return utf8_stats(data).valid;
}

bool source_extension(std::string_view name) {
    const std::string lower = lower_copy(name);
    static constexpr std::array<std::string_view, 26> suffixes = {
        ".c",   ".cc",  ".cpp", ".cxx", ".h",   ".hh",  ".hpp", ".hxx",
        ".cs",  ".java",".js",  ".jsx", ".ts",  ".tsx", ".py",  ".pyw",
        ".rs",  ".go",  ".kt",  ".swift", ".m", ".mm",  ".sh",  ".bash",
        ".ps1", ".lua"};
    for (std::string_view suffix : suffixes) {
        if (ends_with(lower, suffix)) {
            return true;
        }
    }
    return false;
}

void add_text_measures(Report& report, std::span<const std::uint8_t> data) {
    const Utf8Stats utf8 = utf8_stats(data);
    if (!utf8.valid) {
        add_warning(report, "text adapter: input is not valid UTF-8; byte-oriented fallback measures remain valid");
    }

    std::size_t lines = 0;
    for (std::uint8_t c : data) {
        if (c == '\n') {
            ++lines;
        }
    }
    if (!data.empty() && data.back() != '\n') {
        ++lines;
    }

    std::map<std::string, std::uint64_t> words;
    std::uint64_t word_count = 0;
    std::string current;
    auto finish_word = [&]() {
        if (!current.empty()) {
            ++words[current];
            ++word_count;
            current.clear();
        }
    };
    for (std::uint8_t byte : data) {
        const unsigned char c = static_cast<unsigned char>(byte);
        if (ascii_alnum(c) || c == '_' || c >= 0x80) {
            current.push_back(static_cast<char>(c));
        } else {
            finish_word();
        }
    }
    finish_word();

    add_measure(report, "text_characters", "text", static_cast<double>(utf8.codepoints),
                "characters", "estimate", "utf8");
    add_measure(report, "text_lines", "text", static_cast<double>(lines), "lines",
                "estimate", "utf8");
    add_measure(report, "text_words", "text", static_cast<double>(word_count), "words",
                "estimate", "utf8");
    add_measure(report, "text_unique_words", "text", static_cast<double>(words.size()),
                "words", "estimate", "utf8");
    add_measure(report, "text_word_entropy", "entropy",
                entropy_from_counts(words, word_count), "bits/word", "estimate",
                "empirical");
    const double words_per_line =
        lines == 0 ? 0.0 : static_cast<double>(word_count) / static_cast<double>(lines);
    add_measure(report, "text_words_per_line", "text", words_per_line, "words/line",
                "estimate", "utf8");
}

struct SourceInfo {
    std::uint64_t tokens = 0;
    std::uint64_t identifiers = 0;
    std::uint64_t keywords = 0;
    std::uint64_t comment_bytes = 0;
    std::uint64_t string_bytes = 0;
    std::uint64_t max_nesting = 0;
    std::map<std::string, std::uint64_t> token_counts;
};

bool c_keyword(const std::string& token) {
    static const std::set<std::string> keywords = {
        "alignas", "alignof", "auto", "bool", "break", "case", "catch", "char",
        "class", "const", "constexpr", "continue", "default", "delete", "do",
        "double", "else", "enum", "explicit", "extern", "false", "float", "for",
        "friend", "if", "inline", "int", "long", "namespace", "new", "noexcept",
        "nullptr", "operator", "private", "protected", "public", "return", "short",
        "signed", "sizeof", "static", "struct", "switch", "template", "this",
        "throw", "true", "try", "typedef", "typename", "union", "unsigned",
        "using", "virtual", "void", "volatile", "while"};
    return keywords.count(token) != 0;
}

bool python_keyword(const std::string& token) {
    static const std::set<std::string> keywords = {
        "False", "None", "True", "and", "as", "assert", "async", "await",
        "break", "class", "continue", "def", "del", "elif", "else", "except",
        "finally", "for", "from", "global", "if", "import", "in", "is",
        "lambda", "nonlocal", "not", "or", "pass", "raise", "return", "try",
        "while", "with", "yield"};
    return keywords.count(token) != 0;
}

SourceInfo scan_source(std::span<const std::uint8_t> data, bool python) {
    SourceInfo info;
    std::size_t i = 0;
    int depth = 0;
    auto emit = [&](std::string token) {
        ++info.tokens;
        ++info.token_counts[token];
    };
    while (i < data.size()) {
        const unsigned char c = static_cast<unsigned char>(data[i]);
        if (ascii_space(c)) {
            ++i;
            continue;
        }

        if (python && c == '#') {
            const std::size_t start = i;
            while (i < data.size() && data[i] != '\n') {
                ++i;
            }
            info.comment_bytes += i - start;
            continue;
        }
        if (!python && c == '/' && i + 1 < data.size() && data[i + 1] == '/') {
            const std::size_t start = i;
            while (i < data.size() && data[i] != '\n') {
                ++i;
            }
            info.comment_bytes += i - start;
            continue;
        }
        if (!python && c == '/' && i + 1 < data.size() && data[i + 1] == '*') {
            const std::size_t start = i;
            i += 2;
            while (i + 1 < data.size() && !(data[i] == '*' && data[i + 1] == '/')) {
                ++i;
            }
            if (i + 1 < data.size()) {
                i += 2;
            } else {
                i = data.size();
            }
            info.comment_bytes += i - start;
            continue;
        }

        if (c == '"' || c == '\'') {
            const std::uint8_t quote = data[i];
            const std::size_t start = i;
            ++i;
            bool closed = false;
            while (i < data.size()) {
                if (data[i] == '\\') {
                    i += (i + 1 < data.size()) ? 2 : 1;
                    continue;
                }
                if (data[i] == quote) {
                    ++i;
                    closed = true;
                    break;
                }
                ++i;
            }
            info.string_bytes += i - start;
            emit(closed ? "<string>" : "<unterminated-string>");
            continue;
        }

        if (ascii_alpha(c) || c == '_') {
            const std::size_t start = i;
            while (i < data.size()) {
                const unsigned char d = static_cast<unsigned char>(data[i]);
                if (!(ascii_alnum(d) || d == '_')) {
                    break;
                }
                ++i;
            }
            std::string token(reinterpret_cast<const char*>(data.data() + start),
                              i - start);
            ++info.identifiers;
            if (python ? python_keyword(token) : c_keyword(token)) {
                ++info.keywords;
            }
            emit(std::move(token));
            continue;
        }

        if (ascii_digit(c)) {
            const std::size_t start = i;
            while (i < data.size()) {
                const unsigned char d = static_cast<unsigned char>(data[i]);
                if (!(ascii_alnum(d) || d == '_' || d == '.')) {
                    break;
                }
                ++i;
            }
            emit(std::string(reinterpret_cast<const char*>(data.data() + start),
                             i - start));
            continue;
        }

        if (!python) {
            if (c == '{' || c == '(' || c == '[') {
                ++depth;
                info.max_nesting = std::max(info.max_nesting,
                                            static_cast<std::uint64_t>(depth));
            } else if (c == '}' || c == ')' || c == ']') {
                depth = std::max(0, depth - 1);
            }
        }
        emit(std::string(1, static_cast<char>(c)));
        ++i;
    }

    if (python) {
        std::size_t line_begin = 0;
        while (line_begin <= data.size()) {
            std::size_t line_end = line_begin;
            while (line_end < data.size() && data[line_end] != '\n') {
                ++line_end;
            }
            std::size_t columns = 0;
            std::size_t p = line_begin;
            while (p < line_end && (data[p] == ' ' || data[p] == '\t')) {
                columns += (data[p] == '\t') ? 4 : 1;
                ++p;
            }
            info.max_nesting = std::max(info.max_nesting,
                                        static_cast<std::uint64_t>(columns / 4));
            if (line_end == data.size()) {
                break;
            }
            line_begin = line_end + 1;
        }
    }
    return info;
}

void add_source_measures(Report& report, std::span<const std::uint8_t> data) {
    const std::string lower = lower_copy(report.name);
    const bool python = ends_with(lower, ".py") || ends_with(lower, ".pyw");
    const SourceInfo info = scan_source(data, python);

    const double total_bytes = static_cast<double>(data.size());
    const double comment_ratio =
        total_bytes == 0 ? 0.0 : static_cast<double>(info.comment_bytes) / total_bytes;
    const double identifier_ratio =
        info.tokens == 0 ? 0.0 : static_cast<double>(info.identifiers) /
                                     static_cast<double>(info.tokens);
    const double keyword_ratio =
        info.identifiers == 0 ? 0.0 : static_cast<double>(info.keywords) /
                                           static_cast<double>(info.identifiers);

    add_measure(report, "source_tokens", "source", static_cast<double>(info.tokens),
                "tokens", "estimate", python ? "python-lexer" : "c-like-lexer");
    add_measure(report, "source_unique_tokens", "source",
                static_cast<double>(info.token_counts.size()), "tokens", "estimate",
                python ? "python-lexer" : "c-like-lexer");
    add_measure(report, "source_token_entropy", "entropy",
                entropy_from_counts(info.token_counts, info.tokens), "bits/token",
                "estimate", "empirical");
    add_measure(report, "source_comment_ratio", "source", comment_ratio, "fraction",
                "estimate", "lexer");
    add_measure(report, "source_identifier_share", "source", identifier_ratio,
                "fraction", "estimate", "lexer");
    add_measure(report, "source_keyword_share", "source", keyword_ratio, "fraction",
                "estimate", "lexer");
    add_measure(report, "source_max_nesting", "source",
                static_cast<double>(info.max_nesting),
                python ? "indent levels" : "bracket depth", "estimate",
                python ? "indentation" : "delimiters");
    add_measure(report, "source_string_bytes", "source",
                static_cast<double>(info.string_bytes), "bytes", "estimate", "lexer");

    add_warning(report,
                "source adapter uses lexical metrics only; it does not build an AST or "
                "prove semantic equivalence");
    if (info.tokens == 0) {
        add_warning(report, "source adapter found no tokens");
    }
}

struct ExprInfo {
    std::size_t nodes = 0;
    std::size_t depth = 0;
};

class ExpressionParser {
public:
    explicit ExpressionParser(std::string_view text) : text_(text) {}

    std::size_t tokens() const { return tokens_; }
    std::size_t operators() const { return operators_; }
    std::size_t calls() const { return calls_; }
    std::size_t variables() const { return variables_.size(); }

    ExprInfo parse() {
        skip_space();
        if (at_end()) {
            fail("empty expression");
        }
        ExprInfo info = parse_additive();
        skip_space();
        if (!at_end() && peek() == '=') {
            ++position_;
            ++tokens_;
            ++operators_;
            ExprInfo right = parse_additive();
            info.nodes += right.nodes + 1;
            info.depth = std::max(info.depth, right.depth) + 1;
            skip_space();
        }
        if (!at_end()) {
            fail("unexpected trailing input");
        }
        return info;
    }

private:
    [[noreturn]] void fail(const char* message) const {
        throw Error(std::string("expression parse error at byte ") +
                    std::to_string(position_) + ": " + message);
    }

    bool at_end() const { return position_ >= text_.size(); }
    char peek() const { return at_end() ? '\0' : text_[position_]; }
    char peek_next() const {
        return position_ + 1 >= text_.size() ? '\0' : text_[position_ + 1];
    }

    void skip_space() {
        while (!at_end() && ascii_space(static_cast<unsigned char>(peek()))) {
            ++position_;
        }
    }

    bool consume(char wanted) {
        skip_space();
        if (!at_end() && peek() == wanted) {
            ++position_;
            ++tokens_;
            return true;
        }
        return false;
    }

    ExprInfo parse_additive() {
        ExprInfo left = parse_multiplicative();
        while (true) {
            skip_space();
            if (at_end() || (peek() != '+' && peek() != '-')) {
                break;
            }
            ++position_;
            ++tokens_;
            ++operators_;
            ExprInfo right = parse_multiplicative();
            left.nodes += right.nodes + 1;
            left.depth = std::max(left.depth, right.depth) + 1;
        }
        return left;
    }

    ExprInfo parse_multiplicative() {
        ExprInfo left = parse_unary();
        while (true) {
            skip_space();
            const char c = peek();
            if (at_end() || (c != '*' && c != '/' && c != '%')) {
                break;
            }
            ++position_;
            ++tokens_;
            ++operators_;
            ExprInfo right = parse_unary();
            left.nodes += right.nodes + 1;
            left.depth = std::max(left.depth, right.depth) + 1;
        }
        return left;
    }

    ExprInfo parse_unary() {
        skip_space();
        if (!at_end() && (peek() == '+' || peek() == '-')) {
            ++position_;
            ++tokens_;
            ++operators_;
            ExprInfo child = parse_unary();
            child.nodes += 1;
            child.depth += 1;
            return child;
        }
        return parse_power();
    }

    ExprInfo parse_power() {
        ExprInfo left = parse_primary();
        skip_space();
        if (!at_end() && peek() == '^') {
            ++position_;
            ++tokens_;
            ++operators_;
            ExprInfo right = parse_unary();
            left.nodes += right.nodes + 1;
            left.depth = std::max(left.depth, right.depth) + 1;
        }
        return left;
    }

    ExprInfo parse_primary() {
        skip_space();
        if (at_end()) {
            fail("expected a primary expression");
        }

        if (consume('(')) {
            ExprInfo inner = parse_additive();
            if (!consume(')')) {
                fail("expected ')'");
            }
            return inner;
        }

        const char c = peek();
        if (ascii_alpha(static_cast<unsigned char>(c)) || c == '_') {
            const std::size_t start = position_;
            ++position_;
            while (!at_end()) {
                const char d = peek();
                if (!(ascii_alnum(static_cast<unsigned char>(d)) || d == '_')) {
                    break;
                }
                ++position_;
            }
            const std::string name(text_.substr(start, position_ - start));
            ++tokens_;
            skip_space();
            if (!at_end() && peek() == '(') {
                return parse_call();
            }
            variables_.insert(name);
            return ExprInfo{1, 1};
        }

        if (ascii_digit(static_cast<unsigned char>(c)) ||
            (c == '.' && ascii_digit(static_cast<unsigned char>(peek_next())))) {
            parse_number();
            return ExprInfo{1, 1};
        }

        fail("expected a number, name, or parenthesized expression");
    }

    ExprInfo parse_call() {
        ++calls_;
        consume('(');
        ExprInfo result{1, 1};
        skip_space();
        if (consume(')')) {
            return result;
        }
        while (true) {
            ExprInfo argument = parse_additive();
            result.nodes += argument.nodes;
            result.depth = std::max(result.depth, argument.depth + 1);
            if (consume(',')) {
                continue;
            }
            if (!consume(')')) {
                fail("expected ',' or ')' in argument list");
            }
            break;
        }
        return result;
    }

    void parse_number() {
        if (peek() == '0' && (peek_next() == 'x' || peek_next() == 'X')) {
            position_ += 2;
            const std::size_t digits = position_;
            while (!at_end() && ascii_hex(static_cast<unsigned char>(peek()))) {
                ++position_;
            }
            if (position_ == digits) {
                fail("hexadecimal literal has no digits");
            }
        } else {
            bool digits = false;
            while (!at_end() && ascii_digit(static_cast<unsigned char>(peek()))) {
                ++position_;
                digits = true;
            }
            if (!at_end() && peek() == '.') {
                ++position_;
                while (!at_end() && ascii_digit(static_cast<unsigned char>(peek()))) {
                    ++position_;
                    digits = true;
                }
            }
            if (!digits) {
                fail("malformed numeric literal");
            }
            if (!at_end() && (peek() == 'e' || peek() == 'E')) {
                ++position_;
                if (!at_end() && (peek() == '+' || peek() == '-')) {
                    ++position_;
                }
                const std::size_t exponent_start = position_;
                while (!at_end() && ascii_digit(static_cast<unsigned char>(peek()))) {
                    ++position_;
                }
                if (position_ == exponent_start) {
                    fail("exponent has no digits");
                }
            }
        }
        ++tokens_;
    }

    std::string_view text_;
    std::size_t position_ = 0;
    std::size_t tokens_ = 0;
    std::size_t operators_ = 0;
    std::size_t calls_ = 0;
    std::set<std::string> variables_;
};

void add_expression_measures(Report& report, std::span<const std::uint8_t> data) {
    for (std::uint8_t byte : data) {
        if (byte == 0) {
            throw Error("expression adapter received binary data");
        }
    }
    std::string text;
    if (!data.empty()) {
        text.assign(reinterpret_cast<const char*>(data.data()), data.size());
    }
    ExpressionParser parser(text);
    const ExprInfo info = parser.parse();
    add_measure(report, "expr_nodes", "expression",
                static_cast<double>(info.nodes), "nodes", "estimate", "ast");
    add_measure(report, "expr_depth", "expression", static_cast<double>(info.depth),
                "levels", "estimate", "ast");
    add_measure(report, "expr_operators", "expression",
                static_cast<double>(parser.operators()), "operators", "estimate",
                "ast");
    add_measure(report, "expr_calls", "expression",
                static_cast<double>(parser.calls()), "calls", "estimate", "ast");
    add_measure(report, "expr_variables", "expression",
                static_cast<double>(parser.variables()), "names", "estimate", "ast");
    add_measure(report, "expr_tokens", "expression",
                static_cast<double>(parser.tokens()), "tokens", "estimate", "lexer");
    add_warning(report,
                "expression adapter reports a parse tree shape; it does not search "
                "rewrite systems or prove a shortest formula");
}

struct ImageData {
    std::size_t width = 0;
    std::size_t height = 0;
    std::size_t channels = 1;
    unsigned max_value = 255;
    std::vector<std::uint8_t> gray;
    std::string format;
    bool ignores_alpha = false;
};

std::uint64_t read_le(std::span<const std::uint8_t> data,
                      std::size_t offset,
                      std::size_t bytes) {
    if (offset + bytes > data.size() || bytes > 8) {
        throw Error("truncated image header");
    }
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value |= static_cast<std::uint64_t>(data[offset + i]) << (8 * i);
    }
    return value;
}

std::uint32_t read_le32(std::span<const std::uint8_t> data, std::size_t offset) {
    return static_cast<std::uint32_t>(read_le(data, offset, 4));
}

class PnmHeaderReader {
public:
    explicit PnmHeaderReader(std::span<const std::uint8_t> data) : data_(data) {}

    bool next_token(std::string& token) {
        skip();
        if (position_ >= data_.size()) {
            return false;
        }
        const std::size_t start = position_;
        while (position_ < data_.size() &&
               !ascii_space(static_cast<unsigned char>(data_[position_])) &&
               data_[position_] != '#') {
            ++position_;
        }
        token.assign(reinterpret_cast<const char*>(data_.data() + start),
                     position_ - start);
        return !token.empty();
    }

    std::size_t position() const { return position_; }
    void advance(std::size_t count) {
        position_ = std::min(data_.size(), position_ + count);
    }

private:
    void skip() {
        while (position_ < data_.size()) {
            const unsigned char c = static_cast<unsigned char>(data_[position_]);
            if (ascii_space(c)) {
                ++position_;
                continue;
            }
            if (c == '#') {
                while (position_ < data_.size() && data_[position_] != '\n') {
                    ++position_;
                }
                continue;
            }
            break;
        }
    }

    std::span<const std::uint8_t> data_;
    std::size_t position_ = 0;
};

unsigned parse_unsigned_token(const std::string& token, const char* field) {
    if (token.empty()) {
        throw Error(std::string("image header is missing ") + field);
    }
    std::uint64_t value = 0;
    for (char c : token) {
        if (!ascii_digit(static_cast<unsigned char>(c))) {
            throw Error(std::string("invalid ") + field + " in image header");
        }
        if (value > 1000000000ull) {
            throw Error(std::string(field) + " is too large");
        }
        value = value * 10 + static_cast<unsigned>(c - '0');
    }
    return static_cast<unsigned>(value);
}

ImageData parse_pnm(std::span<const std::uint8_t> data) {
    PnmHeaderReader reader(data);
    std::string magic;
    std::string width_token;
    std::string height_token;
    std::string max_token;
    if (!reader.next_token(magic) || (magic != "P5" && magic != "P6")) {
        throw Error("unsupported PNM image");
    }
    if (!reader.next_token(width_token) || !reader.next_token(height_token) ||
        !reader.next_token(max_token)) {
        throw Error("truncated PNM header");
    }
    const unsigned width = parse_unsigned_token(width_token, "width");
    const unsigned height = parse_unsigned_token(height_token, "height");
    const unsigned max_value = parse_unsigned_token(max_token, "maximum value");
    if (width == 0 || height == 0) {
        throw Error("image dimensions must be positive");
    }
    if (max_value == 0 || max_value > 255) {
        throw Error("only 8-bit PNM images are supported");
    }
    if (static_cast<std::uint64_t>(width) * height > kImagePixelLimit) {
        throw Error("image exceeds the 100 megapixel safety limit");
    }

    if (reader.position() < data.size() &&
        ascii_space(static_cast<unsigned char>(data[reader.position()]))) {
        const std::size_t step =
            (data[reader.position()] == '\r' && reader.position() + 1 < data.size() &&
             data[reader.position() + 1] == '\n')
                ? 2
                : 1;
        reader.advance(step);
    }
    const std::size_t channels = magic == "P5" ? 1 : 3;
    const std::uint64_t expected =
        static_cast<std::uint64_t>(width) * height * channels;
    if (reader.position() + expected > data.size()) {
        throw Error("truncated PNM pixel data");
    }

    ImageData image;
    image.width = width;
    image.height = height;
    image.channels = channels;
    image.max_value = max_value;
    image.format = magic;
    image.gray.resize(static_cast<std::size_t>(width) * height);
    const std::uint8_t* samples = data.data() + reader.position();
    for (std::size_t p = 0; p < image.gray.size(); ++p) {
        if (channels == 1) {
            image.gray[p] = samples[p];
        } else {
            const std::uint8_t r = samples[p * 3 + 0];
            const std::uint8_t g = samples[p * 3 + 1];
            const std::uint8_t b = samples[p * 3 + 2];
            image.gray[p] = static_cast<std::uint8_t>(
                (static_cast<unsigned>(r) * 299 + static_cast<unsigned>(g) * 587 +
                 static_cast<unsigned>(b) * 114) /
                1000);
        }
    }
    return image;
}

ImageData parse_bmp(std::span<const std::uint8_t> data) {
    if (data.size() < 54 || data[0] != 'B' || data[1] != 'M') {
        throw Error("unsupported BMP image");
    }
    const std::uint32_t data_offset = read_le32(data, 10);
    const std::uint32_t header_size = read_le32(data, 14);
    if (header_size < 40) {
        throw Error("unsupported BMP header");
    }
    const std::int32_t signed_width = static_cast<std::int32_t>(read_le32(data, 18));
    const std::int32_t signed_height = static_cast<std::int32_t>(read_le32(data, 22));
    const std::uint16_t planes = static_cast<std::uint16_t>(read_le(data, 26, 2));
    const std::uint16_t bits = static_cast<std::uint16_t>(read_le(data, 28, 2));
    const std::uint32_t compression = read_le32(data, 30);
    if (planes != 1 || (bits != 24 && bits != 32) || compression != 0) {
        throw Error("only uncompressed 24-bit or 32-bit BMP images are supported");
    }
    if (signed_width <= 0 || signed_height == 0) {
        throw Error("invalid BMP dimensions");
    }
    const bool top_down = signed_height < 0;
    const std::size_t width = static_cast<std::size_t>(signed_width);
    const std::size_t height = static_cast<std::size_t>(
        top_down ? -static_cast<std::int64_t>(signed_height) : signed_height);
    if (static_cast<std::uint64_t>(width) * height > kImagePixelLimit) {
        throw Error("image exceeds the 100 megapixel safety limit");
    }

    const std::size_t bytes_per_pixel = bits / 8;
    const std::uint64_t stride =
        ((static_cast<std::uint64_t>(width) * bits + 31) / 32) * 4;
    const std::uint64_t required = static_cast<std::uint64_t>(data_offset) +
                                   stride * height;
    if (required > data.size()) {
        throw Error("truncated BMP pixel data");
    }

    ImageData image;
    image.width = width;
    image.height = height;
    image.channels = bytes_per_pixel;
    image.max_value = 255;
    image.format = "bmp";
    image.ignores_alpha = bytes_per_pixel == 4;
    image.gray.resize(width * height);
    for (std::size_t y = 0; y < height; ++y) {
        const std::size_t file_row = top_down ? y : height - 1 - y;
        const std::size_t row_offset =
            static_cast<std::size_t>(data_offset + file_row * stride);
        for (std::size_t x = 0; x < width; ++x) {
            const std::uint8_t b = data[row_offset + x * bytes_per_pixel + 0];
            const std::uint8_t g = data[row_offset + x * bytes_per_pixel + 1];
            const std::uint8_t r = data[row_offset + x * bytes_per_pixel + 2];
            image.gray[y * width + x] = static_cast<std::uint8_t>(
                (static_cast<unsigned>(r) * 299 + static_cast<unsigned>(g) * 587 +
                 static_cast<unsigned>(b) * 114) /
                1000);
        }
    }
    return image;
}

ImageData parse_image(std::span<const std::uint8_t> data) {
    if (data.size() >= 2 && (data[0] == 'P') &&
        (data[1] == '5' || data[1] == '6')) {
        return parse_pnm(data);
    }
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') {
        return parse_bmp(data);
    }
    throw Error("unsupported image format; supported formats are binary PGM/PPM and uncompressed 24/32-bit BMP");
}

void add_image_measures(Report& report, std::span<const std::uint8_t> data) {
    const ImageData image = parse_image(data);
    add_measure(report, "image_width", "image", static_cast<double>(image.width),
                "pixels", "estimate", image.format);
    add_measure(report, "image_height", "image", static_cast<double>(image.height),
                "pixels", "estimate", image.format);
    add_measure(report, "image_channels", "image",
                static_cast<double>(image.channels), "channels", "estimate",
                image.format);
    add_measure(report, "image_pixels", "image",
                static_cast<double>(image.width * image.height), "pixels",
                "estimate", image.format);

    const double pixel_entropy = entropy_from_values(image.gray);
    add_measure(report, "image_pixel_entropy", "entropy", pixel_entropy,
                "bits/pixel", "estimate", "luminance");

    std::vector<std::uint8_t> residuals;
    residuals.reserve(image.gray.size());
    std::uint64_t edge_hits = 0;
    std::uint64_t comparisons = 0;
    for (std::size_t y = 0; y < image.height; ++y) {
        for (std::size_t x = 0; x < image.width; ++x) {
            const std::size_t index = y * image.width + x;
            const int left = x > 0 ? image.gray[index - 1] : 0;
            const int up = y > 0 ? image.gray[index - image.width] : left;
            const int value = image.gray[index];
            residuals.push_back(static_cast<std::uint8_t>((value - left) & 0xFF));
            if (x > 0) {
                ++comparisons;
                if (std::abs(value - left) > 16) {
                    ++edge_hits;
                }
            }
            if (y > 0) {
                ++comparisons;
                if (std::abs(value - up) > 16) {
                    ++edge_hits;
                }
            }
        }
    }
    add_measure(report, "image_residual_entropy", "entropy",
                entropy_from_values(residuals), "bits/residual", "estimate",
                "left-predictor");
    add_measure(report, "image_edge_density", "image",
                comparisons == 0 ? 0.0
                                 : static_cast<double>(edge_hits) /
                                       static_cast<double>(comparisons),
                "fraction", "estimate", "luminance-gradient");
    add_measure(report, "image_max_value", "image",
                static_cast<double>(image.max_value), "sample", "metadata",
                image.format);
    if (image.ignores_alpha) {
        add_warning(report, "image adapter ignored the alpha channel in luminance measures");
    }
    add_warning(report,
                "image measures use an 8-bit luminance reduction; they are not a "
                "colour-managed or perceptual model");
}

constexpr std::size_t kSeriesValueLimit = 1000000;
constexpr double kSeriesMagnitudeLimit = 1e100;

bool series_separator(std::uint8_t c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',' ||
           c == ';';
}

std::vector<double> parse_time_series(std::span<const std::uint8_t> data) {
    std::vector<double> values;
    values.reserve(std::min<std::size_t>(data.size() / 2 + 1,
                                        kSeriesValueLimit));
    std::size_t i = 0;
    while (i < data.size()) {
        while (i < data.size() && series_separator(data[i])) {
            ++i;
        }
        if (i == data.size()) {
            break;
        }
        const std::size_t start = i;
        while (i < data.size() && !series_separator(data[i])) {
            ++i;
        }
        const char* first =
            reinterpret_cast<const char*>(data.data() + start);
        const char* last = reinterpret_cast<const char*>(data.data() + i);
        if (first != last && *first == '+') {
            ++first;
        }
        double value = 0.0;
        const std::from_chars_result parsed =
            std::from_chars(first, last, value, std::chars_format::general);
        if (parsed.ec != std::errc() || parsed.ptr != last ||
            !std::isfinite(value)) {
            throw Error("time-series adapter: invalid numeric token at byte " +
                        std::to_string(start));
        }
        if (std::fabs(value) > kSeriesMagnitudeLimit) {
            throw Error(
                "time-series adapter: numeric magnitude exceeds 1e100 at byte " +
                std::to_string(start));
        }
        if (values.size() >= kSeriesValueLimit) {
            throw Error(
                "time-series adapter: more than 1000000 numeric values");
        }
        values.push_back(value);
    }
    return values;
}

void add_time_series_measures(Report& report,
                              std::span<const std::uint8_t> data) {
    const std::vector<double> values = parse_time_series(data);
    add_measure(report, "series_values", "time-series",
                static_cast<double>(values.size()), "values", "metadata",
                "ordered-values");
    if (values.empty()) {
        add_warning(report, "time-series adapter found no numeric values");
        return;
    }

    double minimum = values.front();
    double maximum = values.front();
    double sum = 0.0;
    for (const double value : values) {
        minimum = std::min(minimum, value);
        maximum = std::max(maximum, value);
        sum += value;
    }
    const double count = static_cast<double>(values.size());
    const double mean = sum / count;
    double squared_deviations = 0.0;
    for (const double value : values) {
        const double delta = value - mean;
        squared_deviations += delta * delta;
    }
    const double variance = squared_deviations / count;
    const double deviation = std::sqrt(std::max(0.0, variance));

    add_measure(report, "series_min", "time-series", minimum, "values",
                "estimate", "ordered-values");
    add_measure(report, "series_max", "time-series", maximum, "values",
                "estimate", "ordered-values");
    add_measure(report, "series_mean", "time-series", mean, "values",
                "estimate", "ordered-values");
    add_measure(report, "series_stddev", "time-series", deviation, "values",
                "estimate", "ordered-values");
    add_measure(report, "series_range", "time-series", maximum - minimum,
                "values", "estimate", "ordered-values");

    if (values.size() < 2) {
        add_warning(report,
                    "time-series adapter needs at least two values for lag, "
                    "trend, and crossing measures");
        return;
    }

    double adjacent_product = 0.0;
    double absolute_difference = 0.0;
    std::size_t crossings = 0;
    for (std::size_t i = 1; i < values.size(); ++i) {
        adjacent_product += (values[i] - mean) * (values[i - 1] - mean);
        absolute_difference += std::fabs(values[i] - values[i - 1]);
        if ((values[i] < 0.0) != (values[i - 1] < 0.0)) {
            ++crossings;
        }
    }
    const double autocorrelation =
        squared_deviations == 0.0
            ? 1.0
            : std::clamp(adjacent_product / squared_deviations, -1.0, 1.0);

    const double center = (count - 1.0) * 0.5;
    double index_covariance = 0.0;
    double index_variance = 0.0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double offset = static_cast<double>(i) - center;
        index_covariance += offset * (values[i] - mean);
        index_variance += offset * offset;
    }
    const double slope =
        index_variance == 0.0 ? 0.0 : index_covariance / index_variance;
    const double pairs = count - 1.0;

    add_measure(report, "series_lag1_autocorrelation", "time-series",
                autocorrelation, "correlation", "estimate", "ordered-values");
    add_measure(report, "series_trend_slope", "time-series", slope,
                "values/sample", "estimate", "ordered-values");
    add_measure(report, "series_mean_abs_difference", "time-series",
                absolute_difference / pairs, "values", "estimate",
                "ordered-values");
    add_measure(report, "series_zero_crossing_rate", "time-series",
                static_cast<double>(crossings) / pairs, "fraction",
                "estimate", "ordered-values");
    add_warning(report,
                "time-series adapter treats whitespace, comma, and semicolon "
                "separated numbers as ordered samples; it does not parse "
                "timestamps or prove a generating model");
}

constexpr std::size_t kGraphTokenLimit = 2000000;

std::vector<std::string> edge_tokens(std::string_view line) {
    std::vector<std::string> tokens;
    std::string token;
    for (const char c : line) {
        if (c == ' ' || c == '\t' || c == '\r' || c == ',') {
            if (!token.empty()) {
                tokens.push_back(std::move(token));
                token.clear();
            }
        } else {
            token.push_back(c);
        }
    }
    if (!token.empty()) {
        tokens.push_back(std::move(token));
    }
    return tokens;
}

void add_graph_measures(Report& report,
                        std::span<const std::uint8_t> data) {
    std::unordered_map<std::string, int> ids;
    std::vector<int> degree;
    std::set<std::pair<int, int>> unique_edges;
    std::size_t edge_count = 0;
    std::size_t token_count = 0;
    std::size_t self_loops = 0;
    std::size_t line_number = 0;
    std::size_t position = 0;
    while (position <= data.size()) {
        const std::size_t line_start = position;
        std::size_t line_end = position;
        while (line_end < data.size() && data[line_end] != '\n') {
            ++line_end;
        }
        ++line_number;
        std::string_view line;
        if (line_end > line_start) {
            line = std::string_view(
                reinterpret_cast<const char*>(data.data() + line_start),
                line_end - line_start);
        }
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        std::size_t first_character = 0;
        while (first_character < line.size() &&
               (line[first_character] == ' ' || line[first_character] == '\t')) {
            ++first_character;
        }
        if (first_character < line.size() &&
            line[first_character] == '#') {
            if (line_end == data.size()) {
                break;
            }
            position = line_end + 1;
            continue;
        }
        const std::vector<std::string> tokens = edge_tokens(line);
        if (tokens.empty()) {
            if (line_end == data.size()) {
                break;
            }
            position = line_end + 1;
            continue;
        }
        token_count += tokens.size();
        if (token_count > kGraphTokenLimit) {
            throw Error("graph adapter: more than 2000000 node labels");
        }
        if (tokens.size() != 2) {
            throw Error("graph adapter: line " + std::to_string(line_number) +
                        " must contain exactly two node labels");
        }
        const auto node_id = [&](const std::string& label) {
            const auto [iterator, inserted] =
                ids.try_emplace(label, static_cast<int>(ids.size()));
            if (inserted) {
                degree.push_back(0);
            }
            return iterator->second;
        };
        const int left = node_id(tokens[0]);
        const int right = node_id(tokens[1]);
        ++edge_count;
        const std::pair<int, int> canonical =
            left < right ? std::pair<int, int>{left, right}
                         : std::pair<int, int>{right, left};
        if (unique_edges.insert(canonical).second) {
            if (left == right) {
                ++self_loops;
                degree[static_cast<std::size_t>(left)] += 2;
            } else {
                ++degree[static_cast<std::size_t>(left)];
                ++degree[static_cast<std::size_t>(right)];
            }
        }
        if (line_end == data.size()) {
            break;
        }
        position = line_end + 1;
    }

    const std::size_t node_count = degree.size();
    add_measure(report, "graph_nodes", "graph",
                static_cast<double>(node_count), "nodes", "metadata",
                "undirected-edge-list");
    add_measure(report, "graph_edges", "graph",
                static_cast<double>(edge_count), "edges", "metadata",
                "undirected-edge-list");
    add_measure(report, "graph_unique_edges", "graph",
                static_cast<double>(unique_edges.size()), "edges", "metadata",
                "undirected-edge-list");
    add_measure(report, "graph_duplicate_edges", "graph",
                static_cast<double>(edge_count - unique_edges.size()), "edges",
                "metadata", "undirected-edge-list");
    add_measure(report, "graph_self_loops", "graph",
                static_cast<double>(self_loops), "edges", "metadata",
                "undirected-edge-list");
    if (node_count == 0) {
        add_warning(report, "graph adapter found no edges");
        return;
    }

    std::vector<int> parent(node_count);
    for (std::size_t i = 0; i < node_count; ++i) {
        parent[i] = static_cast<int>(i);
    }
    const auto find_root = [&](int node) {
        int root = node;
        while (parent[static_cast<std::size_t>(root)] != root) {
            root = parent[static_cast<std::size_t>(root)];
        }
        int current = node;
        while (parent[static_cast<std::size_t>(current)] != current) {
            const int next = parent[static_cast<std::size_t>(current)];
            parent[static_cast<std::size_t>(current)] = root;
            current = next;
        }
        return root;
    };
    std::size_t simple_edges = 0;
    for (const std::pair<int, int>& edge : unique_edges) {
        if (edge.first != edge.second) {
            ++simple_edges;
        }
        const int left_root = find_root(edge.first);
        const int right_root = find_root(edge.second);
        if (left_root != right_root) {
            parent[static_cast<std::size_t>(left_root)] = right_root;
        }
    }
    std::size_t components = 0;
    for (std::size_t i = 0; i < node_count; ++i) {
        if (find_root(static_cast<int>(i)) == static_cast<int>(i)) {
            ++components;
        }
    }

    std::uint64_t degree_sum = 0;
    int maximum_degree = 0;
    for (const int value : degree) {
        maximum_degree = std::max(maximum_degree, value);
        degree_sum += static_cast<std::uint64_t>(value);
    }
    std::vector<std::uint64_t> degree_counts(
        static_cast<std::size_t>(maximum_degree) + 1, 0);
    for (const int value : degree) {
        ++degree_counts[static_cast<std::size_t>(value)];
    }
    const double average_degree =
        static_cast<double>(degree_sum) / static_cast<double>(node_count);
    const double denominator = static_cast<double>(node_count) *
                               (static_cast<double>(node_count) - 1.0) * 0.5;
    const double density =
        denominator == 0.0
            ? 0.0
            : std::clamp(static_cast<double>(simple_edges) / denominator, 0.0,
                         1.0);

    add_measure(report, "graph_components", "graph",
                static_cast<double>(components), "components", "estimate",
                "undirected-edge-list");
    add_measure(report, "graph_density", "graph", density, "fraction",
                "estimate", "undirected-edge-list");
    add_measure(report, "graph_average_degree", "graph", average_degree,
                "edges/node", "estimate", "undirected-edge-list");
    add_measure(report, "graph_max_degree", "graph",
                static_cast<double>(maximum_degree), "edges/node", "estimate",
                "undirected-edge-list");
    double degree_entropy = 0.0;
    for (const std::uint64_t count : degree_counts) {
        if (count != 0) {
            const double p = static_cast<double>(count) /
                             static_cast<double>(node_count);
            degree_entropy -= p * std::log(p) / kLog2;
        }
    }
    degree_entropy = std::max(0.0, degree_entropy);
    add_measure(report, "graph_degree_entropy", "entropy", degree_entropy,
                "bits/node", "estimate", "undirected-edge-list");
    add_warning(report,
                "graph adapter treats every non-comment line as one "
                "undirected edge 'u v'; duplicate edges do not add weight and "
                "self-loops contribute two to degree");
}

}  // namespace

Domain detect_domain(std::string_view name, std::span<const std::uint8_t> data) {
    if (data.size() >= 2) {
        if (data[0] == 'P' && (data[1] == '5' || data[1] == '6')) {
            return Domain::image;
        }
        if (data[0] == 'B' && data[1] == 'M') {
            return Domain::image;
        }
    }
    if (source_extension(name)) {
        return Domain::source;
    }
    if (plausible_text(data)) {
        return Domain::text;
    }
    return Domain::bytes;
}

void apply_domain_adapter(Report& report,
                          std::span<const std::uint8_t> data,
                          Domain domain,
                          bool explicit_domain) {
    switch (domain) {
    case Domain::text:
        add_text_measures(report, data);
        break;
    case Domain::source:
        add_source_measures(report, data);
        break;
    case Domain::expression:
        add_expression_measures(report, data);
        break;
    case Domain::image:
        try {
            add_image_measures(report, data);
        } catch (const Error& error) {
            if (explicit_domain) {
                throw;
            }
            add_warning(report, std::string("image adapter: ") + error.what());
        }
        break;
    case Domain::time_series:
        try {
            add_time_series_measures(report, data);
        } catch (const Error& error) {
            if (explicit_domain) {
                throw;
            }
            add_warning(report, error.what());
        }
        break;
    case Domain::graph:
        try {
            add_graph_measures(report, data);
        } catch (const Error& error) {
            if (explicit_domain) {
                throw;
            }
            add_warning(report, error.what());
        }
        break;
    case Domain::bytes:
    case Domain::automatic:
        break;
    }
}

}  // namespace cx::detail
