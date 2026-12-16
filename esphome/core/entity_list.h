#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "esphome/core/helpers.h"

namespace esphome {

template<typename T, size_t N> class EntityList {
 public:
  using value_type = T;

  class const_iterator {
   public:
    const_iterator(const EntityList *list, size_t index) : list_(list), index_(index) {}
    T operator*() const { return (*this->list_)[this->index_]; }
    const_iterator &operator++() {
      this->index_++;
      return *this;
    }
    bool operator==(const const_iterator &other) const { return this->index_ == other.index_; }
    bool operator!=(const const_iterator &other) const { return this->index_ != other.index_; }

   protected:
    const EntityList *list_;
    size_t index_;
  };

  constexpr EntityList() noexcept {}
  EntityList(const EntityList &) = delete;
  EntityList &operator=(const EntityList &) = delete;

  bool push_back(T value) {
    if (this->fixed_count_ < N) {
      this->fixed_[this->fixed_count_++] = value;
      return true;
    }
    if (this->extra_count_ == this->extra_capacity_ && !this->grow_())
      return false;
    this->extra_[this->extra_count_++] = value;
    return true;
  }

  bool remove(T value) {
    for (size_t i = 0; i < this->fixed_count_; i++) {
      if (this->fixed_[i] != value)
        continue;
      for (size_t j = i + 1; j < this->fixed_count_; j++)
        this->fixed_[j - 1] = this->fixed_[j];
      if (this->extra_count_ > 0) {
        this->fixed_[this->fixed_count_ - 1] = this->extra_[0];
        this->erase_extra_(0);
      } else {
        this->fixed_count_--;
      }
      return true;
    }
    for (size_t i = 0; i < this->extra_count_; i++) {
      if (this->extra_[i] == value) {
        this->erase_extra_(i);
        return true;
      }
    }
    return false;
  }

  size_t size() const { return this->fixed_count_ + this->extra_count_; }
  bool empty() const { return this->size() == 0; }
  T operator[](size_t i) const { return i < this->fixed_count_ ? this->fixed_[i] : this->extra_[i - this->fixed_count_]; }
  const_iterator begin() const { return const_iterator(this, 0); }
  const_iterator end() const { return const_iterator(this, this->size()); }

 protected:
  bool grow_() {
    const uint16_t capacity = this->extra_capacity_ == 0 ? 4 : this->extra_capacity_ * 2;
    RAMAllocator<T> allocator;
    T *grown = allocator.allocate(capacity);
    if (grown == nullptr)
      return false;
    for (uint16_t i = 0; i < this->extra_count_; i++)
      grown[i] = this->extra_[i];
    if (this->extra_ != nullptr)
      allocator.deallocate(this->extra_, this->extra_capacity_);
    this->extra_ = grown;
    this->extra_capacity_ = capacity;
    return true;
  }

  void erase_extra_(size_t index) {
    for (size_t j = index + 1; j < this->extra_count_; j++)
      this->extra_[j - 1] = this->extra_[j];
    this->extra_count_--;
    if (this->extra_count_ == 0) {
      RAMAllocator<T>().deallocate(this->extra_, this->extra_capacity_);
      this->extra_ = nullptr;
      this->extra_capacity_ = 0;
    }
  }

  std::array<T, N> fixed_;
  size_t fixed_count_{0};
  T *extra_{nullptr};
  uint16_t extra_count_{0};
  uint16_t extra_capacity_{0};
};

}
