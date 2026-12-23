// Этап 3: реализация mini-JSON. Строгий однопроходный парсер без рекурсии
// вглубь стека на гигантских вложенностях (файл зоны — килобайты, но
// глубина ограничена проверкой, чтобы битый файл не уронил стек).
// Числа — через strtod (NaN/inf не принимаются: JSON их запрещает).

#include "mini_json.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace unav::mj {
namespace {

constexpr int kMaxDepth = 32;   // глубина вложенности (файл зоны — плоский)
constexpr std::size_t kMaxItems = 4096;   // элементов в одном array/object

struct Parser {
    const char* start = nullptr;
    const char* p = nullptr;
    const char* end = nullptr;
    std::string error;

    bool fail(const std::string& msg) {
        if (error.empty()) {
            error = msg + " (offset " +
                    std::to_string(static_cast<std::size_t>(p - start)) + ")";
        }
        return false;
    }

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
            ++p;
        }
    }

    bool parse_value(Value* out, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        skip_ws();
        if (p >= end) {
            return fail("unexpected end of input");
        }
        const char c = *p;
        if (c == '{') return parse_object(out, depth);
        if (c == '[') return parse_array(out, depth);
        if (c == '"') return parse_string_value(out);
        if (c == 't' || c == 'f') return parse_bool(out);
        if (c == 'n') return parse_null(out);
        return parse_number(out);
    }

    bool parse_object(Value* out, int depth) {
        out->type = Value::Type::Object;
        ++p;  // '{'
        skip_ws();
        if (p < end && *p == '}') {
            ++p;
            return true;
        }
        while (true) {
            skip_ws();
            if (p >= end) return fail("unterminated object");
            if (*p != '"') return fail("expected object key string");
            Value key;
            if (!parse_string_value(&key)) return false;
            skip_ws();
            if (p >= end || *p != ':') return fail("expected ':' after key");
            ++p;
            Value val;
            if (!parse_value(&val, depth + 1)) return false;
            if (out->fields.size() >= kMaxItems) {
                return fail("too many object fields");
            }
            out->fields.emplace_back(key.str, std::move(val));
            skip_ws();
            if (p >= end) return fail("unterminated object");
            if (*p == ',') { ++p; continue; }
            if (*p == '}') { ++p; return true; }
            return fail("expected ',' or '}' in object");
        }
    }

    bool parse_array(Value* out, int depth) {
        out->type = Value::Type::Array;
        ++p;  // '['
        skip_ws();
        if (p < end && *p == ']') {
            ++p;
            return true;
        }
        while (true) {
            Value val;
            if (!parse_value(&val, depth + 1)) return false;
            if (out->items.size() >= kMaxItems) {
                return fail("too many array items");
            }
            out->items.push_back(std::move(val));
            skip_ws();
            if (p >= end) return fail("unterminated array");
            if (*p == ',') { ++p; continue; }
            if (*p == ']') { ++p; return true; }
            return fail("expected ',' or ']' in array");
        }
    }

    bool parse_string_value(Value* out) {
        out->type = Value::Type::String;
        ++p;  // '"'
        while (p < end) {
            const char c = *p;
            if (c == '"') {
                ++p;
                return true;
            }
            if (c == '\\') {
                if (p + 1 >= end) return fail("bad escape");
                const char e = p[1];
                switch (e) {
                    case '"': out->str += '"'; break;
                    case '\\': out->str += '\\'; break;
                    case '/': out->str += '/'; break;
                    case 'b': out->str += '\b'; break;
                    case 'f': out->str += '\f'; break;
                    case 'n': out->str += '\n'; break;
                    case 'r': out->str += '\r'; break;
                    case 't': out->str += '\t'; break;
                    case 'u': {
                        // \uXXXX — только BMP, суррогатные пары не нужны
                        // (ASCII-ключи схемы + русские имена в UTF-8 «как есть»).
                        if (p + 5 >= end) return fail("bad \\u escape");
                        unsigned cp = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = p[2 + i];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp += static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') cp += static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp += static_cast<unsigned>(h - 'A' + 10);
                            else return fail("bad \\u hex");
                        }
                        if (cp < 0x80) {
                            out->str += static_cast<char>(cp);
                        } else if (cp < 0x800) {
                            out->str += static_cast<char>(0xC0 | (cp >> 6));
                            out->str += static_cast<char>(0x80 | (cp & 0x3F));
                        } else {
                            out->str += static_cast<char>(0xE0 | (cp >> 12));
                            out->str += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                            out->str += static_cast<char>(0x80 | (cp & 0x3F));
                        }
                        p += 4;   // основную обработку сделает общий ++p ниже
                        break;
                    }
                    default:
                        return fail("unsupported escape");
                }
                p += 2;
                continue;
            }
            // Управляющие символы (< 0x20) в строках запрещены стандартом.
            if (static_cast<unsigned char>(c) < 0x20) {
                return fail("control char in string");
            }
            out->str += c;
            ++p;
        }
        return fail("unterminated string");
    }

    bool parse_bool(Value* out) {
        if (std::strncmp(p, "true", 4) == 0) {
            out->type = Value::Type::Bool;
            out->boolean = true;
            p += 4;
            return true;
        }
        if (std::strncmp(p, "false", 5) == 0) {
            out->type = Value::Type::Bool;
            out->boolean = false;
            p += 5;
            return true;
        }
        return fail("bad literal");
    }

    bool parse_null(Value* out) {
        if (std::strncmp(p, "null", 4) == 0) {
            out->type = Value::Type::Null;
            p += 4;
            return true;
        }
        return fail("bad literal");
    }

    bool parse_number(Value* out) {
        char* num_end = nullptr;
        const double v = std::strtod(p, &num_end);
        if (num_end == p) {
            return fail("bad number");
        }
        if (std::isinf(v) || std::isnan(v)) {
            return fail("number out of range");
        }
        out->type = Value::Type::Number;
        out->number = v;
        p = num_end;
        return true;
    }
};

}  // namespace

const Value* Value::find(const char* key) const {
    if (type != Type::Object) {
        return nullptr;
    }
    for (const auto& f : fields) {
        if (f.first == key) {
            return &f.second;
        }
    }
    return nullptr;
}

const Value* Value::at(std::size_t i) const {
    if (type != Type::Array || i >= items.size()) {
        return nullptr;
    }
    return &items[i];
}

std::size_t Value::size() const {
    return type == Type::Array ? items.size()
         : type == Type::Object ? fields.size()
         : 0;
}

bool Value::as_bool(bool def) const {
    return type == Type::Bool ? boolean : def;
}

double Value::as_number(double def) const {
    return type == Type::Number ? number : def;
}

const std::string& Value::as_string(const std::string& def) const {
    return type == Type::String ? str : def;
}

std::unique_ptr<Value> parse(const std::string& text, std::string* error) {
    Parser ps;
    ps.start = text.c_str();
    ps.p = ps.start;
    ps.end = ps.start + text.size();

    auto root = std::make_unique<Value>();
    if (!ps.parse_value(root.get(), 0)) {
        if (error != nullptr) {
            *error = ps.error;
        }
        return nullptr;
    }
    ps.skip_ws();
    if (ps.p != ps.end) {
        if (error != nullptr) {
            *error = "trailing data after JSON value";
        }
        return nullptr;
    }
    return root;
}

}  // namespace unav::mj
