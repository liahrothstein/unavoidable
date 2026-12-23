#pragma once
// Этап 3: минимальный JSON-парсер под формат зоны (план §5.2). В third_party
// есть только cgltf (его JSON-движок закрыт внутри GLB-парсинга), а тянуть
// nlohmann извне — ломать самодостаточность репозитория (offline-CI, все
// зависимости vendored). Схема зоны фиксирована и hand-crafted, поэтому
// хватает строгого подмножества: object / array / string / number / bool /
// null, без float-краёв и экзотики стандарта (комментарии запрещены).
//
// Это НЕ валидатор стандарта RFC 8259: парсер принимает всё, что пишет
// рука или простой скрипт, и отклоняет мусор (тест зоны это закрепляет).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace unav::mj {

// Значение JSON. Union не используем (нет trivial-типов со string/vector) —
// все члены по значению, для нашей схемы накладные расходы не важны.
struct Value {
    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<Value> items;                          // Array
    std::vector<std::pair<std::string, Value>> fields;  // Object (порядок сохранён)

    // Поле объекта по ключу; nullptr, если нет / не объект.
    const Value* find(const char* key) const;
    // Элемент массива; nullptr, если вне диапазона / не массив.
    const Value* at(std::size_t i) const;

    // Число элементов (array/object); 0 для скаляров.
    std::size_t size() const;

    // Доступ с дефолтом: не тот тип → def (схема зоны простая, строгих
    // ошибок типов достаточно на этапе parse — здесь только удобство).
    bool as_bool(bool def) const;
    double as_number(double def) const;
    const std::string& as_string(const std::string& def) const;
};

// Парсинг. Ошибка синтаксиса → nullptr + сообщение в *error (если не null).
std::unique_ptr<Value> parse(const std::string& text, std::string* error);

}  // namespace unav::mj
