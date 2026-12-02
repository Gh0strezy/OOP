#ifndef LAB5_SHARED_PTR_H
#define LAB5_SHARED_PTR_H

#include <cstddef>
#include <limits>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace shared_ptr_detail {

constexpr std::size_t unlimitedOwners = (std::numeric_limits<std::size_t>::max)();

template <typename T>
constexpr bool supportedObject = std::is_object<T>::value && !std::is_array<T>::value;

// Для T[] ранг равен 1, а граница первого измерения неизвестна.
template <typename T>
constexpr bool supportedArray = std::is_array<T>::value && std::rank<T>::value == 1
    && std::extent<T>::value == 0;

// Единственная инстанциация счётчика для всех типов и лимитов.
template <typename Tag>
struct ActiveResources {
    static std::size_t count;
};

template <typename Tag>
std::size_t ActiveResources<Tag>::count = 0;

using GlobalResources = ActiveResources<void>;

template <typename T, std::size_t MaxOwners>
class SharedOwner;

} // namespace shared_ptr_detail

/// Возвращает число владельцев, читая закрытый блок управления.
template <typename T, std::size_t MaxOwners>
std::size_t ownerCount(
    const shared_ptr_detail::SharedOwner<T, MaxOwners>& owner) noexcept;

namespace shared_ptr_detail {

/// Общая реализация совместного владения объектом или массивом.
template <typename T, std::size_t MaxOwners>
class SharedOwner {
    static_assert(MaxOwners > 0, "MaxOwners must be positive");

public:
    using Element = typename std::remove_extent<T>::type;

    Element* get() const noexcept {
        return control_ ? control_->resource.get() : nullptr;
    }

    explicit operator bool() const noexcept { return get() != nullptr; }

    void reset() noexcept { release(); }

    /// Число ресурсов во всех инстанциациях SharedPtr, один массив — один ресурс.
    static std::size_t activeCount() noexcept { return GlobalResources::count; }

protected:
    SharedOwner() noexcept = default;

    explicit SharedOwner(Element* pointer) {
        if (pointer) {
            // Если выделение блока бросит исключение, локальный unique_ptr освободит ресурс.
            std::unique_ptr<T> resource(pointer);
            control_ = new ControlBlock{std::move(resource), 1};
            ++GlobalResources::count;
        }
    }

    SharedOwner(const SharedOwner& other) : control_(other.control_) {
        if (control_) {
            // Копии делят блок управления и увеличивают только число его владельцев.
            if (control_->owners == MaxOwners) {
                throw std::overflow_error("SharedPtr owner limit reached");
            }
            ++control_->owners;
        }
    }

    SharedOwner(SharedOwner&& other) noexcept : control_(other.control_) {
        // Перемещение переносит существующее владение, поэтому счётчики не меняются.
        other.control_ = nullptr;
    }

    SharedOwner& operator=(const SharedOwner& other) {
        if (control_ != other.control_) {
            // Сначала получаем новое владение. Если копирование не удалось, *this не изменится.
            SharedOwner copy(other);
            std::swap(control_, copy.control_);
            // Старый блок теперь принадлежит временной копии до выхода из этого блока.
        }
        return *this;
    }

    SharedOwner& operator=(SharedOwner&& other) noexcept {
        if (this != &other) {
            release();
            control_ = other.control_;
            other.control_ = nullptr;
        }
        return *this;
    }

    ~SharedOwner() { release(); }

private:
    struct ControlBlock {
        // std::unique_ptr<T[]> уничтожает ресурс через delete[].
        std::unique_ptr<T> resource;
        std::size_t owners;
    };

    ControlBlock* control_ = nullptr;

    void release() noexcept {
        ControlBlock* control = control_;
        control_ = nullptr;
        if (control && --control->owners == 0) {
            // Деструктор блока вызывает деструктор unique_ptr и освобождает ресурс.
            delete control;
            --GlobalResources::count;
        }
    }

    // Доступ к закрытому блоку получает соответствующая инстанциация ownerCount.
    friend std::size_t ::ownerCount<T, MaxOwners>(const SharedOwner& owner) noexcept;
};

} // namespace shared_ptr_detail

template <typename T, std::size_t MaxOwners>
std::size_t ownerCount(
    const shared_ptr_detail::SharedOwner<T, MaxOwners>& owner) noexcept {
    return owner.control_ ? owner.control_->owners : 0;
}

/// Совместное владение одним объектом. MaxOwners задаёт предел числа владельцев.
template <typename T, std::size_t MaxOwners = shared_ptr_detail::unlimitedOwners,
          typename = typename std::enable_if<shared_ptr_detail::supportedObject<T>
                                            || shared_ptr_detail::supportedArray<T>>::type>
class SharedPtr : public shared_ptr_detail::SharedOwner<T, MaxOwners> {
    using Base = shared_ptr_detail::SharedOwner<T, MaxOwners>;

public:
    SharedPtr() noexcept = default;
    explicit SharedPtr(T* pointer) : Base(pointer) {}

    T& operator*() const noexcept { return *this->get(); }
    T* operator->() const noexcept { return this->get(); }
};

/// Частичная специализация для одномерных динамических массивов.
template <typename T, std::size_t MaxOwners>
class SharedPtr<T[], MaxOwners, void>
    : public shared_ptr_detail::SharedOwner<T[], MaxOwners> {
    using Base = shared_ptr_detail::SharedOwner<T[], MaxOwners>;

public:
    SharedPtr() noexcept = default;
    explicit SharedPtr(T* pointer) : Base(pointer) {}

    /// Предусловия: указатель владеет массивом, index находится в пределах массива.
    T& operator[](std::size_t index) const noexcept { return this->get()[index]; }
};

/// Создаёт одиночный объект, передавая аргументы его конструктору.
template <typename T, std::size_t MaxOwners = shared_ptr_detail::unlimitedOwners,
          typename... Args>
typename std::enable_if<shared_ptr_detail::supportedObject<T>
                            && std::is_constructible<T, Args...>::value,
                        SharedPtr<T, MaxOwners>>::type
make_shared(Args&&... args) {
    // std::forward сохраняет категорию каждого аргумента для конструктора T.
    return SharedPtr<T, MaxOwners>(new T(std::forward<Args>(args)...));
}

/// Создаёт массив заданного размера с инициализацией элементов значением.
template <typename T, std::size_t MaxOwners = shared_ptr_detail::unlimitedOwners>
typename std::enable_if<shared_ptr_detail::supportedArray<T>, SharedPtr<T, MaxOwners>>::type
make_shared(std::size_t size) {
    using Element = typename std::remove_extent<T>::type;
    return SharedPtr<T, MaxOwners>(new Element[size]());
}

/// Выводит управляемый объект или признак пустого указателя.
template <typename T>
void printShared(std::ostream& out, const SharedPtr<T>& pointer) {
    if (pointer) {
        out << *pointer;
    } else {
        out << "empty";
    }
}

/// Выводит true или false независимо от флагов форматирования потока.
template <>
inline void printShared<bool>(std::ostream& out, const SharedPtr<bool>& pointer) {
    out << (pointer ? (*pointer ? "true" : "false") : "empty");
}

#endif // LAB5_SHARED_PTR_H
