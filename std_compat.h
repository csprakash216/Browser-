// std_compat.h
//
// Drop-in replacement for the commonly used WTF (WebKit) types, built only on
// the C++17 standard library. Written from scratch: it contains no WebKit/WTF
// source code, so it carries no LGPL obligations. It is your own code - add
// your company's license header here.
//
// Covers: Vector, HashMap, HashSet, Deque, RefCounted / ThreadSafeRefCounted,
//         Ref, RefPtr, adoptRef, Lock, Locker, LockHolder, holdLock,
//         Function, makeUnique, makeString, notFound.
//
// Differences from WTF you must fix by hand (the compiler will point at them):
//   * HashMap iteration: entry.key / entry.value  ->  entry.first / entry.second
//     (AddResult::iterator->key / ->value         ->  ->first / ->second)
//   * WTF::String -> std::string:
//       String::number(x)  -> std::to_string(x)
//       s.utf8().data()    -> s.c_str()
//       s.isEmpty()        -> s.empty()
//       s.isNull()         -> use std::optional<std::string> if null matters
//   * Function<> is std::function, so the callable must be copyable.
//     For move-only lambdas use std::move_only_function (C++23) or a shared_ptr.
//   * Condition -> std::condition_variable; wait(locker) instead of wait(lock).
//
// Define COMPAT_NO_GLOBAL_NAMES before including if you do not want the
// unqualified names (Vector, HashMap, ...) in the global namespace.

#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace compat {

constexpr size_t notFound = static_cast<size_t>(-1);

// ---------------------------------------------------------------- Vector ----

template<typename T>
class Vector : public std::vector<T> {
public:
    using Base = std::vector<T>;
    using Base::Base;
    using Base::insert;

    bool isEmpty() const { return this->empty(); }

    template<typename U> void append(U&& value) { this->push_back(std::forward<U>(value)); }
    template<typename... Args> T& constructAndAppend(Args&&... args) { return this->emplace_back(std::forward<Args>(args)...); }
    void appendVector(const Vector& other) { Base::insert(this->end(), other.begin(), other.end()); }

    template<typename U> void insert(size_t position, U&& value) { Base::insert(this->begin() + position, std::forward<U>(value)); }

    void reserveCapacity(size_t n) { this->reserve(n); }
    void grow(size_t n) { this->resize(n); }
    void shrink(size_t n) { this->resize(n); }
    void shrinkToFit() { this->shrink_to_fit(); }

    T& first() { return this->front(); }
    const T& first() const { return this->front(); }
    T& last() { return this->back(); }
    const T& last() const { return this->back(); }

    void removeLast() { this->pop_back(); }
    T takeLast()
    {
        T value = std::move(this->back());
        this->pop_back();
        return value;
    }

    void remove(size_t position) { this->erase(this->begin() + position); }
    void remove(size_t position, size_t count) { this->erase(this->begin() + position, this->begin() + position + count); }

    template<typename U> size_t find(const U& value) const
    {
        auto it = std::find(this->begin(), this->end(), value);
        return it == this->end() ? notFound : static_cast<size_t>(it - this->begin());
    }
    template<typename U> bool contains(const U& value) const { return find(value) != notFound; }

    template<typename Predicate> size_t findIf(Predicate predicate) const
    {
        auto it = std::find_if(this->begin(), this->end(), predicate);
        return it == this->end() ? notFound : static_cast<size_t>(it - this->begin());
    }
    template<typename Predicate> bool containsIf(Predicate predicate) const { return findIf(predicate) != notFound; }

    template<typename U> bool removeFirst(const U& value)
    {
        size_t index = find(value);
        if (index == notFound)
            return false;
        remove(index);
        return true;
    }
    template<typename Predicate> bool removeFirstMatching(Predicate predicate)
    {
        size_t index = findIf(predicate);
        if (index == notFound)
            return false;
        remove(index);
        return true;
    }
    template<typename U> size_t removeAll(const U& value)
    {
        return removeAllMatching([&](const T& item) { return item == value; });
    }
    template<typename Predicate> size_t removeAllMatching(Predicate predicate)
    {
        auto newEnd = std::remove_if(this->begin(), this->end(), predicate);
        size_t removed = static_cast<size_t>(this->end() - newEnd);
        this->erase(newEnd, this->end());
        return removed;
    }
};

// --------------------------------------------------------------- HashMap ----

template<typename K, typename V, typename Hash = std::hash<K>, typename Equal = std::equal_to<K>>
class HashMap {
public:
    using Map = std::unordered_map<K, V, Hash, Equal>;
    using iterator = typename Map::iterator;
    using const_iterator = typename Map::const_iterator;

    struct AddResult {
        typename Map::iterator iterator;
        bool isNewEntry;
    };

    HashMap() = default;
    HashMap(std::initializer_list<std::pair<const K, V>> list) : m_map(list) { }

    size_t size() const { return m_map.size(); }
    bool isEmpty() const { return m_map.empty(); }
    void clear() { m_map.clear(); }

    iterator begin() { return m_map.begin(); }
    iterator end() { return m_map.end(); }
    const_iterator begin() const { return m_map.begin(); }
    const_iterator end() const { return m_map.end(); }

    // Inserts only if the key is missing (existing value is kept).
    template<typename KK, typename VV> AddResult add(KK&& key, VV&& value)
    {
        auto result = m_map.try_emplace(std::forward<KK>(key), std::forward<VV>(value));
        return { result.first, result.second };
    }
    // Inserts or overwrites.
    template<typename KK, typename VV> AddResult set(KK&& key, VV&& value)
    {
        auto result = m_map.insert_or_assign(std::forward<KK>(key), std::forward<VV>(value));
        return { result.first, result.second };
    }
    // Inserts functor() only if the key is missing.
    template<typename KK, typename Functor> AddResult ensure(KK&& key, Functor&& functor)
    {
        auto it = m_map.find(key);
        if (it != m_map.end())
            return { it, false };
        auto result = m_map.emplace(std::forward<KK>(key), functor());
        return { result.first, true };
    }

    iterator find(const K& key) { return m_map.find(key); }
    const_iterator find(const K& key) const { return m_map.find(key); }
    bool contains(const K& key) const { return m_map.find(key) != m_map.end(); }

    // Returns a default-constructed V when the key is missing (like WTF).
    V get(const K& key) const
    {
        auto it = m_map.find(key);
        return it == m_map.end() ? V() : it->second;
    }
    std::optional<V> getOptional(const K& key) const
    {
        auto it = m_map.find(key);
        if (it == m_map.end())
            return std::nullopt;
        return it->second;
    }

    bool remove(const K& key) { return m_map.erase(key) > 0; }
    bool remove(iterator it)
    {
        if (it == m_map.end())
            return false;
        m_map.erase(it);
        return true;
    }
    template<typename Predicate> bool removeIf(Predicate predicate)
    {
        bool removedAny = false;
        for (auto it = m_map.begin(); it != m_map.end();) {
            if (predicate(*it)) {
                it = m_map.erase(it);
                removedAny = true;
            } else
                ++it;
        }
        return removedAny;
    }
    V take(const K& key)
    {
        auto it = m_map.find(key);
        if (it == m_map.end())
            return V();
        V value = std::move(it->second);
        m_map.erase(it);
        return value;
    }

    // WTF returns lazy ranges; these return copies (fine for range-for).
    Vector<K> keys() const
    {
        Vector<K> result;
        result.reserve(m_map.size());
        for (auto& entry : m_map)
            result.push_back(entry.first);
        return result;
    }
    Vector<V> values() const
    {
        Vector<V> result;
        result.reserve(m_map.size());
        for (auto& entry : m_map)
            result.push_back(entry.second);
        return result;
    }

    V& operator[](const K& key) { return m_map[key]; }

    Map& underlying() { return m_map; }
    const Map& underlying() const { return m_map; }

private:
    Map m_map;
};

// --------------------------------------------------------------- HashSet ----

template<typename T, typename Hash = std::hash<T>, typename Equal = std::equal_to<T>>
class HashSet {
public:
    using Set = std::unordered_set<T, Hash, Equal>;
    using iterator = typename Set::iterator;
    using const_iterator = typename Set::const_iterator;

    struct AddResult {
        typename Set::iterator iterator;
        bool isNewEntry;
    };

    HashSet() = default;
    HashSet(std::initializer_list<T> list) : m_set(list) { }

    size_t size() const { return m_set.size(); }
    bool isEmpty() const { return m_set.empty(); }
    void clear() { m_set.clear(); }

    iterator begin() { return m_set.begin(); }
    iterator end() { return m_set.end(); }
    const_iterator begin() const { return m_set.begin(); }
    const_iterator end() const { return m_set.end(); }

    template<typename U> AddResult add(U&& value)
    {
        auto result = m_set.insert(std::forward<U>(value));
        return { result.first, result.second };
    }
    bool contains(const T& value) const { return m_set.find(value) != m_set.end(); }
    iterator find(const T& value) { return m_set.find(value); }
    const_iterator find(const T& value) const { return m_set.find(value); }
    bool remove(const T& value) { return m_set.erase(value) > 0; }
    std::optional<T> take(const T& value)
    {
        auto it = m_set.find(value);
        if (it == m_set.end())
            return std::nullopt;
        T result = *it;
        m_set.erase(it);
        return result;
    }

    Set& underlying() { return m_set; }
    const Set& underlying() const { return m_set; }

private:
    Set m_set;
};

// ----------------------------------------------------------------- Deque ----

template<typename T>
class Deque : public std::deque<T> {
public:
    using Base = std::deque<T>;
    using Base::Base;

    bool isEmpty() const { return this->empty(); }
    template<typename U> void append(U&& value) { this->push_back(std::forward<U>(value)); }
    template<typename U> void prepend(U&& value) { this->push_front(std::forward<U>(value)); }
    T& first() { return this->front(); }
    const T& first() const { return this->front(); }
    T& last() { return this->back(); }
    const T& last() const { return this->back(); }
    void removeFirst() { this->pop_front(); }
    void removeLast() { this->pop_back(); }
    T takeFirst()
    {
        T value = std::move(this->front());
        this->pop_front();
        return value;
    }
    T takeLast()
    {
        T value = std::move(this->back());
        this->pop_back();
        return value;
    }
};

// ------------------------------------------------- Intrusive ref counting ----
// New objects start with a reference count of 1; adoptRef() takes over that
// first reference without adding another (same model as WTF).

template<typename T>
class RefCounted {
public:
    void ref() const { m_refCount.fetch_add(1, std::memory_order_relaxed); }
    void deref() const
    {
        if (m_refCount.fetch_sub(1, std::memory_order_acq_rel) == 1)
            delete static_cast<const T*>(this);
    }
    bool hasOneRef() const { return m_refCount.load(std::memory_order_acquire) == 1; }
    unsigned refCount() const { return m_refCount.load(std::memory_order_acquire); }

protected:
    RefCounted() = default;
    ~RefCounted() = default;
    RefCounted(const RefCounted&) = delete;
    RefCounted& operator=(const RefCounted&) = delete;

private:
    mutable std::atomic<unsigned> m_refCount { 1 };
};

// The counter above is atomic, so the same class is safe across threads.
template<typename T> using ThreadSafeRefCounted = RefCounted<T>;

struct AdoptTag { };

// Ref<T>: never null (except after being moved from).
template<typename T>
class Ref {
public:
    Ref(T& object) : m_ptr(&object) { m_ptr->ref(); }
    Ref(T& object, AdoptTag) : m_ptr(&object) { }
    Ref(const Ref& other) : m_ptr(other.m_ptr) { m_ptr->ref(); }
    template<typename U> Ref(const Ref<U>& other) : m_ptr(other.ptr()) { m_ptr->ref(); }
    Ref(Ref&& other) noexcept : m_ptr(other.leakRef()) { }
    template<typename U> Ref(Ref<U>&& other) : m_ptr(other.leakRef()) { }
    ~Ref()
    {
        if (m_ptr)
            m_ptr->deref();
    }

    Ref& operator=(Ref other) noexcept
    {
        std::swap(m_ptr, other.m_ptr);
        return *this;
    }

    T* operator->() const { return m_ptr; }
    T& operator*() const { return *m_ptr; }
    T& get() const { return *m_ptr; }
    T* ptr() const { return m_ptr; }
    operator T&() const { return *m_ptr; }

    T* leakRef()
    {
        T* p = m_ptr;
        m_ptr = nullptr;
        return p;
    }

private:
    T* m_ptr;
};

template<typename T> Ref<T> adoptRef(T& object) { return Ref<T>(object, AdoptTag { }); }

template<typename T>
class RefPtr {
public:
    RefPtr() = default;
    RefPtr(std::nullptr_t) { }
    RefPtr(T* p) : m_ptr(p)
    {
        if (m_ptr)
            m_ptr->ref();
    }
    RefPtr(T* p, AdoptTag) : m_ptr(p) { }
    RefPtr(const RefPtr& other) : RefPtr(other.m_ptr) { }
    template<typename U> RefPtr(const RefPtr<U>& other) : RefPtr(other.get()) { }
    RefPtr(RefPtr&& other) noexcept : m_ptr(other.leakRef()) { }
    template<typename U> RefPtr(RefPtr<U>&& other) : m_ptr(other.leakRef()) { }
    template<typename U> RefPtr(const Ref<U>& other) : RefPtr(other.ptr()) { }
    template<typename U> RefPtr(Ref<U>&& other) : m_ptr(other.leakRef()) { }
    ~RefPtr()
    {
        if (m_ptr)
            m_ptr->deref();
    }

    RefPtr& operator=(RefPtr other) noexcept
    {
        std::swap(m_ptr, other.m_ptr);
        return *this;
    }

    T* get() const { return m_ptr; }
    T* operator->() const { return m_ptr; }
    T& operator*() const { return *m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }
    bool operator!() const { return !m_ptr; }

    T* leakRef()
    {
        T* p = m_ptr;
        m_ptr = nullptr;
        return p;
    }
    Ref<T> releaseNonNull() { return adoptRef(*leakRef()); }

private:
    T* m_ptr { nullptr };
};

template<typename T> RefPtr<T> adoptRef(T* p) { return RefPtr<T>(p, AdoptTag { }); }

template<typename T, typename U> bool operator==(const RefPtr<T>& a, const RefPtr<U>& b) { return a.get() == b.get(); }
template<typename T, typename U> bool operator!=(const RefPtr<T>& a, const RefPtr<U>& b) { return a.get() != b.get(); }
template<typename T, typename U> bool operator==(const RefPtr<T>& a, U* b) { return a.get() == b; }
template<typename T, typename U> bool operator!=(const RefPtr<T>& a, U* b) { return a.get() != b; }
template<typename T> bool operator==(const RefPtr<T>& a, std::nullptr_t) { return !a.get(); }
template<typename T> bool operator!=(const RefPtr<T>& a, std::nullptr_t) { return a.get(); }

// ----------------------------------------------------------------- Locks ----

using Lock = std::mutex;

template<typename Mutex>
class Locker : public std::unique_lock<Mutex> {
public:
    using std::unique_lock<Mutex>::unique_lock;
};
template<typename Mutex> Locker(Mutex&) -> Locker<Mutex>;

using LockHolder = Locker<Lock>;
inline LockHolder holdLock(Lock& lock) { return LockHolder(lock); }

// -------------------------------------------------------------- Utilities ---

template<typename Signature> using Function = std::function<Signature>;

template<typename T, typename... Args>
std::unique_ptr<T> makeUnique(Args&&... args) { return std::make_unique<T>(std::forward<Args>(args)...); }

// Concatenates strings, chars and numbers into one std::string.
template<typename... Args>
std::string makeString(Args&&... args)
{
    std::ostringstream stream;
    (stream << ... << std::forward<Args>(args));
    return stream.str();
}

} // namespace compat

#ifndef COMPAT_NO_GLOBAL_NAMES
using compat::adoptRef;
using compat::Deque;
using compat::Function;
using compat::HashMap;
using compat::HashSet;
using compat::holdLock;
using compat::Lock;
using compat::Locker;
using compat::LockHolder;
using compat::makeString;
using compat::makeUnique;
using compat::notFound;
using compat::Ref;
using compat::RefCounted;
using compat::RefPtr;
using compat::ThreadSafeRefCounted;
using compat::Vector;
#endif
