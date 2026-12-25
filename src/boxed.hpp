#pragma once

#include <memory>
#include <optional>
#include <utility>

namespace twa {

template <typename T>
class Boxed {
public:
    Boxed() = default;

    Boxed(std::nullopt_t) {}

    Boxed(T one) : held_(std::make_unique<T>(std::move(one))) {}

    Boxed(std::optional<T> one) : held_(one ? std::make_unique<T>(std::move(*one)) : nullptr) {}

    Boxed(const Boxed& other) : held_(other.held_ != nullptr ? std::make_unique<T>(*other.held_) : nullptr) {}

    Boxed(Boxed&& other) noexcept = default;

    Boxed& operator=(Boxed other) noexcept {
        held_ = std::move(other.held_);

        return *this;
    }

    ~Boxed() = default;

    [[nodiscard]] explicit operator bool() const noexcept { return held_ != nullptr; }

    [[nodiscard]] bool has_value() const noexcept { return held_ != nullptr; }

    [[nodiscard]] T& operator*() noexcept { return *held_; }

    [[nodiscard]] const T& operator*() const noexcept { return *held_; }

    [[nodiscard]] T* operator->() noexcept { return held_.get(); }

    [[nodiscard]] const T* operator->() const noexcept { return held_.get(); }

    [[nodiscard]] std::optional<T> unboxed() const { return held_ != nullptr ? std::optional<T>{*held_} : std::nullopt; }

    friend bool operator==(const Boxed& one, const Boxed& other) { return one.held_ == nullptr || other.held_ == nullptr ? one.held_ == other.held_ : *one.held_ == *other.held_; }

private:
    std::unique_ptr<T> held_;
};

}
