#include "SharedPtr.h"

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// При некорректном выражении подстановка отбрасывает специализацию,
// и компилятор выбирает основной шаблон со значением false.
template <typename T, typename = void>
struct CanMakeShared : std::false_type {};

template <typename T>
struct CanMakeShared<T, decltype(void(::make_shared<T>()))> : std::true_type {};

template <typename T, typename = void>
struct HasSharedPtr : std::false_type {};

template <typename T>
struct HasSharedPtr<T, decltype(void(sizeof(SharedPtr<T>)))> : std::true_type {};

static_assert(CanMakeShared<int>::value, "int must be supported");
static_assert(!CanMakeShared<void>::value && !HasSharedPtr<void>::value,
              "void must be rejected");
static_assert(!CanMakeShared<int()>::value && !HasSharedPtr<int()>::value,
              "functions must be rejected");
static_assert(!HasSharedPtr<int[3]>::value && !HasSharedPtr<int[][3]>::value,
              "only one-dimensional unbounded arrays are supported");

void check(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void testFile(const char* path) {
    std::ifstream input(path);
    check(static_cast<bool>(input), "Cannot open the data file");

    // Векторы удерживают ресурсы до конца теста, поэтому их число совпадает с числом записей.
    std::vector<SharedPtr<int>> objects;
    std::vector<SharedPtr<int[]>> arrays;
    for (int i = 0; i < 10; ++i) {
        std::string kind;
        check(static_cast<bool>(input >> kind), "Expected ten records");
        if (kind == "value") {
            int value;
            check(static_cast<bool>(input >> value), "Expected an integer");
            objects.push_back(::make_shared<int>(value));
            const auto copy = objects.back();
            check(*copy == value && ownerCount(copy) == 2, "Scalar copy failed");
            printShared(std::cout, copy);
        } else if (kind == "array") {
            std::size_t size;
            check(static_cast<bool>(input >> size) && size > 0 && size <= 1000,
                  "Invalid array size");
            auto array = ::make_shared<int[]>(size);
            for (std::size_t j = 0; j < size; ++j) {
                check(array[j] == 0, "Array was not value-initialized");
                check(static_cast<bool>(input >> array[j]), "Missing array element");
            }
            arrays.push_back(array);
            check(ownerCount(array) == 2 && arrays.back().get() == array.get(),
                  "Array copy failed");
            std::cout << '[';
            for (std::size_t j = 0; j < size; ++j) {
                std::cout << (j == 0 ? "" : ", ") << arrays.back()[j];
            }
            std::cout << ']';
        } else {
            throw std::runtime_error("Unknown record type");
        }
        std::cout << '\n';
        check(SharedPtr<int>::activeCount() == static_cast<std::size_t>(i + 1),
              "Global counter disagrees with the number of records");
    }
    std::string extra;
    check(!(input >> extra) && input.eof(), "Unexpected data after the tenth record");
    check(!objects.empty() && !arrays.empty(), "Both record types must be tested");
}

// Независимый счётчик живых экземпляров помогает проверить вызов деструкторов.
struct Tracked {
    explicit Tracked(int initial = 0) : value(initial) { ++alive; }
    ~Tracked() { --alive; }

    static int alive;
    int value;
};

int Tracked::alive = 0;

void testOwnership() {
    auto object = ::make_shared<Tracked>(42);
    auto copy = ::make_shared<Tracked>(7);
    copy = object;
    check(ownerCount(object) == 2 && Tracked::alive == 1, "Copy assignment failed");
    auto moved = std::move(copy);
    check(!copy && ownerCount(copy) == 0 && moved->value == 42, "Move failed");
    copy = std::move(moved);
    check(!moved && ownerCount(copy) == 2, "Move assignment failed");
    object.reset();
    check(!object && ownerCount(copy) == 1, "Reset released a shared resource");

    auto array = ::make_shared<Tracked[]>(3);
    auto arrayCopy = array;
    array.reset();
    // После сброса первого владельца живы три элемента массива и одиночный объект.
    check(Tracked::alive == 4 && ownerCount(arrayCopy) == 1,
          "Array died before the last owner");
    arrayCopy.reset();
    check(Tracked::alive == 1, "Array elements were not destroyed");
    copy.reset();
    check(Tracked::alive == 0, "Object was not destroyed");
}

void testOwnerLimit() {
    auto object = ::make_shared<int, 1>(8);
    auto target = ::make_shared<int, 1>(3);
    try {
        target = object;
        throw std::runtime_error("Owner limit was not enforced");
    } catch (const std::overflow_error&) {
        // Оба указателя должны сохранить прежние ресурсы после неудачного присваивания.
        check(ownerCount(object) == 1 && *target == 3 && ownerCount(target) == 1,
              "Failed assignment changed an owner");
        check(SharedPtr<bool>::activeCount() == 2, "Counter must be shared across types");
    }
}

void testSpecializedOutput() {
    std::ostringstream out;
    printShared(out, ::make_shared<bool>(true));
    out << ' ';
    printShared(out, ::make_shared<bool>(false));
    out << ' ';
    printShared(out, SharedPtr<bool>());
    check(out.str() == "true false empty", "Unexpected bool formatting");
}

} // namespace

int main(int argc, char* argv[]) {
    try {
        testFile(argc > 1 ? argv[1] : "data/shared_objects.txt");
        check(SharedPtr<int[]>::activeCount() == 0, "File records were not released");
        testOwnership();
        testOwnerLimit();
        testSpecializedOutput();
        check(SharedPtr<int>::activeCount() == 0, "Managed resources remain");
        std::cout << "All tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Test failed: " << error.what() << '\n';
        return 1;
    }
}
