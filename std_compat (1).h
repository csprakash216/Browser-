// std_compat.h - standard C++17 replacements for selected WebKit WTF facilities.
//
// Independent implementation. It contains no WebKit/WTF source code: only the
// public names of WTF types and member functions are reused so that existing
// call sites need few edits. Add your own licence header here.
//
// Requirements: C++17 (GCC >= 8, Clang >= 7). Works with -fno-exceptions and
// -fno-rtti. No WebKit, GLib, ICU or bmalloc headers are included.
//
// Configuration macros (define before including):
//   STD_COMPAT_ASSERTS_ENABLED  1/0. Default: 1 unless NDEBUG is defined.
//   STD_COMPAT_GLOBAL_NAMES     Put String, Vector, HashMap, ... into the
//                               global namespace (WTF's Forward.h does this
//                               for WTF names). Off by default.
//   STD_COMPAT_WTF_MACROS       Define ASSERT, RELEASE_ASSERT, CRASH,
//                               WTFMove, WTF_MAKE_FAST_ALLOCATED, ... if they
//                               are not defined already. Off by default.
//
// Ownership rules (see the report, section 5):
//   String, CString, AtomString  immutable, shared, atomically ref-counted.
//   StringView                   non-owning; must not outlive its source.
//   RefCounted<T>                intrusive, NOT thread-safe (like WTF).
//   ThreadSafeRefCounted<T>      intrusive, atomic count.
//   Ref<T> / RefPtr<T>           own one intrusive reference.
//   WeakPtr<T>                   does not own; becomes null when the object
//                                (its CanMakeWeakPtr base) is destroyed.
//   UniqueRef<T>                 sole owner, never null (except moved-from).
//   Function<R(A...)>            move-only owner of a callable.

#pragma once

#if __cplusplus < 201703L
#error "std_compat.h requires C++17 or later"
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#endif

// ============================================================ assertions ===

#ifndef STD_COMPAT_ASSERTS_ENABLED
#if defined(NDEBUG)
#define STD_COMPAT_ASSERTS_ENABLED 0
#else
#define STD_COMPAT_ASSERTS_ENABLED 1
#endif
#endif

namespace std_compat {
namespace detail {

[[noreturn]] inline void fatal(const char* file, int line, const char* what)
{
    std::fprintf(stderr, "std_compat fatal error: %s at %s:%d\n", what, file, line);
    std::fflush(stderr);
    std::abort();
}

// Lets the assertion macros accept an optional message after the condition
// without needing an empty __VA_ARGS__ (which -pedantic rejects in C++17).
template<typename Condition, typename... Rest>
constexpr bool firstArgument(const Condition& condition, const Rest&...)
{
    return static_cast<bool>(condition);
}

} // namespace detail
} // namespace std_compat

#define STD_COMPAT_CRASH() ::std_compat::detail::fatal(__FILE__, __LINE__, "crash")
#define STD_COMPAT_RELEASE_ASSERT(...) \
    do { \
        if (!::std_compat::detail::firstArgument(__VA_ARGS__)) \
            ::std_compat::detail::fatal(__FILE__, __LINE__, "assertion failed: " #__VA_ARGS__); \
    } while (0)
#define STD_COMPAT_RELEASE_ASSERT_NOT_REACHED() ::std_compat::detail::fatal(__FILE__, __LINE__, "unreachable code reached")

#if STD_COMPAT_ASSERTS_ENABLED
#define STD_COMPAT_ASSERT(...) STD_COMPAT_RELEASE_ASSERT(__VA_ARGS__)
#define STD_COMPAT_ASSERT_NOT_REACHED() STD_COMPAT_RELEASE_ASSERT_NOT_REACHED()
#else
#define STD_COMPAT_ASSERT(...) ((void)0)
#define STD_COMPAT_ASSERT_NOT_REACHED() ((void)0)
#endif

namespace std_compat {

inline constexpr size_t notFound = ~size_t { 0 };

// =========================================================== allocation ===
// Replaces wtf/FastMalloc.h. Uses the C allocator; aborts when memory runs
// out, as fastMalloc does. Memory from these functions is freed with fastFree.

inline void* fastMalloc(size_t size)
{
    void* p = std::malloc(size ? size : 1);
    if (!p)
        STD_COMPAT_CRASH();
    return p;
}
inline void* fastZeroedMalloc(size_t size)
{
    void* p = std::calloc(1, size ? size : 1);
    if (!p)
        STD_COMPAT_CRASH();
    return p;
}
inline void* fastCalloc(size_t count, size_t size)
{
    void* p = std::calloc(count ? count : 1, size ? size : 1);
    if (!p)
        STD_COMPAT_CRASH();
    return p;
}
inline void* fastRealloc(void* p, size_t size)
{
    void* q = std::realloc(p, size ? size : 1);
    if (!q)
        STD_COMPAT_CRASH();
    return q;
}
inline void* tryFastMalloc(size_t size) noexcept { return std::malloc(size ? size : 1); }
inline void* tryFastZeroedMalloc(size_t size) noexcept { return std::calloc(1, size ? size : 1); }
inline void fastFree(void* p) noexcept { std::free(p); }

// Allocator policy type with the same static interface shape as WTF's.
struct FastMalloc {
    static void* malloc(size_t bytes) { return fastMalloc(bytes); }
    static void* tryMalloc(size_t bytes) { return tryFastMalloc(bytes); }
    static void* zeroedMalloc(size_t bytes) { return fastZeroedMalloc(bytes); }
    static void* realloc(void* block, size_t bytes) { return fastRealloc(block, bytes); }
    static void free(void* block) { fastFree(block); }
};

// ========================================================== utilities ===

template<typename To, typename From>
inline To bitwise_cast(const From& from)
{
    static_assert(sizeof(To) == sizeof(From), "bitwise_cast needs equal sizes");
    static_assert(std::is_trivially_copyable<To>::value && std::is_trivially_copyable<From>::value,
        "bitwise_cast needs trivially copyable types");
    std::remove_const_t<To> to;
    std::memcpy(&to, &from, sizeof(To));
    return to;
}

template<typename T, typename... Args>
inline std::unique_ptr<T> makeUnique(Args&&... args)
{
    return std::make_unique<T>(std::forward<Args>(args)...);
}

namespace detail {
template<typename... Fs> struct Overload : Fs... {
    using Fs::operator()...;
};
template<typename... Fs> Overload(Fs...) -> Overload<Fs...>;
} // namespace detail

// switchOn(variant, lambda1, lambda2, ...) == std::visit with an overload set.
template<typename Variant, typename... Fs>
inline decltype(auto) switchOn(Variant&& variant, Fs&&... fs)
{
    return std::visit(detail::Overload<std::decay_t<Fs>...> { std::forward<Fs>(fs)... }, std::forward<Variant>(variant));
}

// ======================================================== ASCII helpers ===

constexpr bool isASCII(char c) { return !(static_cast<unsigned char>(c) & 0x80); }
constexpr bool isASCIISpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
constexpr bool isASCIIDigit(char c) { return c >= '0' && c <= '9'; }
constexpr bool isASCIIAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
constexpr char toASCIILower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c; }
constexpr char toASCIIUpper(char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c; }

inline bool equalIgnoringASCIICase(std::string_view a, std::string_view b)
{
    return a.size() == b.size()
        && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return toASCIILower(x) == toASCIILower(y); });
}

inline std::string_view trimASCIISpace(std::string_view s)
{
    size_t begin = 0, end = s.size();
    while (begin < end && isASCIISpace(s[begin]))
        ++begin;
    while (end > begin && isASCIISpace(s[end - 1]))
        --end;
    return s.substr(begin, end - begin);
}

// ============================================================ Unicode ===
// UTF-8 is the storage encoding of String. These helpers convert to and from
// UTF-16 and Latin-1. Invalid input is either rejected or replaced by U+FFFD.

namespace unicode {

constexpr char32_t replacementCharacter = 0xFFFD;

// Decodes one scalar value starting at s[i]. Returns false for an invalid or
// truncated sequence (overlong forms, surrogates and values > U+10FFFF are
// invalid). On failure `length` is the number of bytes to skip.
inline bool decodeOne(std::string_view s, size_t i, char32_t& out, size_t& length)
{
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    if (b0 < 0x80) {
        out = b0;
        length = 1;
        return true;
    }
    size_t need;
    char32_t minimum;
    if ((b0 & 0xE0) == 0xC0) {
        need = 1;
        out = b0 & 0x1F;
        minimum = 0x80;
    } else if ((b0 & 0xF0) == 0xE0) {
        need = 2;
        out = b0 & 0x0F;
        minimum = 0x800;
    } else if ((b0 & 0xF8) == 0xF0) {
        need = 3;
        out = b0 & 0x07;
        minimum = 0x10000;
    } else {
        length = 1;
        return false;
    }
    size_t consumed = 1;
    for (size_t k = 0; k < need; ++k) {
        if (i + consumed >= s.size()) {
            length = consumed;
            return false;
        }
        const unsigned char b = static_cast<unsigned char>(s[i + consumed]);
        if ((b & 0xC0) != 0x80) {
            length = consumed;
            return false;
        }
        out = (out << 6) | (b & 0x3F);
        ++consumed;
    }
    length = consumed;
    if (out < minimum || out > 0x10FFFF || (out >= 0xD800 && out <= 0xDFFF))
        return false;
    return true;
}

inline void appendUTF8(std::string& out, char32_t c)
{
    if (c < 0x80) {
        out.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

inline bool isValidUTF8(std::string_view s)
{
    char32_t c;
    size_t length;
    for (size_t i = 0; i < s.size(); i += length) {
        if (!decodeOne(s, i, c, length))
            return false;
    }
    return true;
}

inline std::string replaceInvalidUTF8(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    char32_t c;
    size_t length;
    for (size_t i = 0; i < s.size(); i += length) {
        if (decodeOne(s, i, c, length))
            out.append(s.data() + i, length);
        else
            appendUTF8(out, replacementCharacter);
    }
    return out;
}

inline std::u16string utf8ToUTF16(std::string_view s)
{
    std::u16string out;
    out.reserve(s.size());
    char32_t c;
    size_t length;
    for (size_t i = 0; i < s.size(); i += length) {
        if (!decodeOne(s, i, c, length))
            c = replacementCharacter;
        if (c >= 0x10000) {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        } else {
            out.push_back(static_cast<char16_t>(c));
        }
    }
    return out;
}

// Unpaired surrogates become U+FFFD.
inline std::string utf16ToUTF8(const char16_t* s, size_t n)
{
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        char32_t c = s[i];
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (s[i + 1] - 0xDC00);
                ++i;
            } else {
                c = replacementCharacter;
            }
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            c = replacementCharacter;
        }
        appendUTF8(out, c);
    }
    return out;
}

inline std::string latin1ToUTF8(const char* s, size_t n)
{
    std::string out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i)
        appendUTF8(out, static_cast<unsigned char>(s[i]));
    return out;
}

// Characters above U+00FF (and invalid bytes) become '?'.
inline std::string utf8ToLatin1(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    char32_t c;
    size_t length;
    for (size_t i = 0; i < s.size(); i += length) {
        if (decodeOne(s, i, c, length) && c <= 0xFF)
            out.push_back(static_cast<char>(c));
        else
            out.push_back('?');
    }
    return out;
}

} // namespace unicode

// ===================================================== number formatting ===

namespace detail {

// Shortest round-trip decimal form, laid out with the ECMAScript
// Number::toString rules (ECMA-262), which is the output format WTF uses for
// String::number(double). Works in any C locale (only digits are read back).
template<typename F>
inline size_t formatShortest(F value, char* out, size_t capacity)
{
    static_assert(std::is_floating_point<F>::value, "floating point only");
    auto put = [&](const char* text) {
        size_t n = std::strlen(text);
        std::memcpy(out, text, n);
        return n;
    };
    if (std::isnan(value))
        return put("NaN");
    if (std::isinf(value))
        return put(value > 0 ? "Infinity" : "-Infinity");
    if (value == 0)
        return put("0");

    constexpr int maxDigits = std::is_same<F, float>::value ? 9 : 17;
    char tmp[64];
    for (int precision = 1; precision <= maxDigits; ++precision) {
        std::snprintf(tmp, sizeof(tmp), "%.*e", precision - 1, static_cast<double>(value));
        F back;
        if constexpr (std::is_same<F, float>::value)
            back = std::strtof(tmp, nullptr);
        else
            back = static_cast<F>(std::strtod(tmp, nullptr));
        if (back == value)
            break;
    }
    // tmp is "[-]d[.ddd]e[+-]xx"; the decimal separator may be locale-specific.
    bool negative = tmp[0] == '-';
    char digits[32];
    int k = 0;
    const char* p = tmp + (negative ? 1 : 0);
    for (; *p && *p != 'e' && *p != 'E'; ++p) {
        if (isASCIIDigit(*p) && k < 31)
            digits[k++] = *p;
    }
    int exponent = std::atoi(*p ? p + 1 : "0");
    int n = exponent + 1; // position of the decimal point relative to the digits

    std::string result;
    if (negative)
        result.push_back('-');
    if (k <= n && n <= 21) {
        result.append(digits, static_cast<size_t>(k));
        result.append(static_cast<size_t>(n - k), '0');
    } else if (0 < n && n <= 21) {
        result.append(digits, static_cast<size_t>(n));
        result.push_back('.');
        result.append(digits + n, static_cast<size_t>(k - n));
    } else if (-6 < n && n <= 0) {
        result.append("0.");
        result.append(static_cast<size_t>(-n), '0');
        result.append(digits, static_cast<size_t>(k));
    } else {
        result.push_back(digits[0]);
        if (k > 1) {
            result.push_back('.');
            result.append(digits + 1, static_cast<size_t>(k - 1));
        }
        result.push_back('e');
        result.push_back(n - 1 < 0 ? '-' : '+');
        result.append(std::to_string(std::abs(n - 1)));
    }
    size_t length = std::min(result.size(), capacity);
    std::memcpy(out, result.data(), length);
    return length;
}

template<typename I>
inline size_t formatInteger(I value, char* out, size_t capacity)
{
    auto result = std::to_chars(out, out + capacity, value);
    return static_cast<size_t>(result.ptr - out);
}

} // namespace detail

// ============================================================ Function ===
// Move-only type-erased callable (WTF::Function is move-only too). Callables
// up to three pointers in size are stored inline, larger ones on the heap.
// Calling an empty Function aborts.

template<typename> class Function;

template<typename R, typename... Args>
class Function<R(Args...)> {
    static constexpr size_t inlineSize = 3 * sizeof(void*);
    using Storage = std::aligned_storage_t<inlineSize, alignof(std::max_align_t)>;

    struct Operations {
        R (*invoke)(void* storage, Args&&... args);
        void (*relocate)(void* destination, void* source) noexcept;
        void (*destroy)(void* storage) noexcept;
    };

    template<typename F>
    static constexpr bool storedInline = sizeof(F) <= sizeof(Storage)
        && alignof(F) <= alignof(Storage) && std::is_nothrow_move_constructible<F>::value;

    template<typename F>
    static R call(F& f, Args&&... args)
    {
        if constexpr (std::is_void<R>::value)
            std::invoke(f, std::forward<Args>(args)...);
        else
            return std::invoke(f, std::forward<Args>(args)...);
    }

    template<typename F>
    static const Operations* operationsFor()
    {
        if constexpr (storedInline<F>) {
            static constexpr Operations ops {
                [](void* s, Args&&... args) -> R { return call(*static_cast<F*>(s), std::forward<Args>(args)...); },
                [](void* d, void* s) noexcept {
                    ::new (d) F(std::move(*static_cast<F*>(s)));
                    static_cast<F*>(s)->~F();
                },
                [](void* s) noexcept { static_cast<F*>(s)->~F(); },
            };
            return &ops;
        } else {
            static constexpr Operations ops {
                [](void* s, Args&&... args) -> R { return call(**static_cast<F**>(s), std::forward<Args>(args)...); },
                [](void* d, void* s) noexcept { *static_cast<F**>(d) = *static_cast<F**>(s); },
                [](void* s) noexcept { delete *static_cast<F**>(s); },
            };
            return &ops;
        }
    }

public:
    Function() noexcept = default;
    Function(std::nullptr_t) noexcept { }

    template<typename F, typename D = std::decay_t<F>,
        typename = std::enable_if_t<!std::is_same<D, Function>::value && std::is_invocable_r<R, D&, Args...>::value>>
    Function(F&& f)
    {
        if constexpr (std::is_pointer<D>::value || std::is_member_pointer<D>::value) {
            if (!f)
                return;
        }
        if constexpr (storedInline<D>)
            ::new (static_cast<void*>(&m_storage)) D(std::forward<F>(f));
        else
            *reinterpret_cast<D**>(&m_storage) = new D(std::forward<F>(f));
        m_operations = operationsFor<D>();
    }

    Function(Function&& other) noexcept { moveFrom(other); }
    Function& operator=(Function&& other) noexcept
    {
        if (this != &other) {
            reset();
            moveFrom(other);
        }
        return *this;
    }
    Function& operator=(std::nullptr_t) noexcept
    {
        reset();
        return *this;
    }
    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;
    ~Function() { reset(); }

    R operator()(Args... args) const
    {
        STD_COMPAT_RELEASE_ASSERT(m_operations, "called an empty Function");
        return m_operations->invoke(&m_storage, std::forward<Args>(args)...);
    }

    explicit operator bool() const noexcept { return m_operations; }

private:
    void reset() noexcept
    {
        if (m_operations) {
            m_operations->destroy(&m_storage);
            m_operations = nullptr;
        }
    }
    void moveFrom(Function& other) noexcept
    {
        if (other.m_operations) {
            other.m_operations->relocate(&m_storage, &other.m_storage);
            m_operations = other.m_operations;
            other.m_operations = nullptr;
        }
    }

    mutable Storage m_storage;
    const Operations* m_operations { nullptr };
};

// ========================================================= ref counting ===

// Intrusive, single-thread reference count; objects start with one
// reference, which adoptRef() takes over. With assertions enabled, use from
// a second thread while the object is shared aborts (WTF asserts the same).
template<typename T, typename Deleter = std::default_delete<T>>
class RefCounted {
public:
    void ref() const
    {
        checkThread();
        ++m_count;
    }
    void deref() const
    {
        checkThread();
        STD_COMPAT_ASSERT(m_count > 0, "deref of a dead object");
        if (--m_count == 0) {
            auto* self = const_cast<T*>(static_cast<const T*>(this));
            Deleter {}(self);
        }
    }
    bool hasOneRef() const { return m_count == 1; }
    unsigned refCount() const { return m_count; }

    RefCounted(const RefCounted&) = delete;
    RefCounted& operator=(const RefCounted&) = delete;

protected:
    RefCounted() = default;
    ~RefCounted() = default;

private:
    void checkThread() const
    {
#if STD_COMPAT_ASSERTS_ENABLED
        // Whoever holds the only reference may hand the object to another thread.
        if (m_count <= 1)
            m_owner = std::this_thread::get_id();
        else
            STD_COMPAT_ASSERT(m_owner == std::this_thread::get_id(), "RefCounted shared across threads; use ThreadSafeRefCounted");
#endif
    }

    mutable unsigned m_count { 1 };
#if STD_COMPAT_ASSERTS_ENABLED
    mutable std::thread::id m_owner { std::this_thread::get_id() };
#endif
};

// Only DestructionThread::Any exists here: there is no main run loop to post
// destruction to. Code that uses Main or MainRunLoop must be redesigned.
enum class DestructionThread { Any };

template<typename T, DestructionThread = DestructionThread::Any>
class ThreadSafeRefCounted {
public:
    void ref() const { m_count.fetch_add(1, std::memory_order_relaxed); }
    void deref() const
    {
        if (m_count.fetch_sub(1, std::memory_order_acq_rel) == 1)
            delete static_cast<const T*>(this);
    }
    bool hasOneRef() const { return m_count.load(std::memory_order_acquire) == 1; }
    unsigned refCount() const { return m_count.load(std::memory_order_acquire); }

    ThreadSafeRefCounted(const ThreadSafeRefCounted&) = delete;
    ThreadSafeRefCounted& operator=(const ThreadSafeRefCounted&) = delete;

protected:
    ThreadSafeRefCounted() = default;
    ~ThreadSafeRefCounted() = default;

private:
    mutable std::atomic<unsigned> m_count = 1;
};

struct AdoptTag { };

// Ref<T>: owns one reference to a non-null object.
template<typename T>
class Ref {
public:
    using ValueType = T;

    Ref(T& object) : m_pointee(&object) { m_pointee->ref(); }
    Ref(T& object, AdoptTag) : m_pointee(&object) { }
    Ref(const Ref& other) : m_pointee(other.m_pointee) { m_pointee->ref(); }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    Ref(const Ref<U>& other) : m_pointee(other.ptr()) { m_pointee->ref(); }
    Ref(Ref&& other) noexcept : m_pointee(std::exchange(other.m_pointee, nullptr)) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    Ref(Ref<U>&& other) noexcept : m_pointee(&other.leakRef()) { }
    ~Ref()
    {
        if (m_pointee)
            m_pointee->deref();
    }

    Ref& operator=(T& object)
    {
        Ref(object).swap(*this);
        return *this;
    }
    Ref& operator=(const Ref& other)
    {
        Ref(other).swap(*this);
        return *this;
    }
    Ref& operator=(Ref&& other) noexcept
    {
        Ref(std::move(other)).swap(*this);
        return *this;
    }
    template<typename U> Ref& operator=(Ref<U>&& other)
    {
        Ref(std::move(other)).swap(*this);
        return *this;
    }

    T* operator->() const { return checked(); }
    T& operator*() const { return *checked(); }
    T* ptr() const { return checked(); }
    T& get() const { return *checked(); }
    operator T&() const { return *checked(); }

    Ref copyRef() const { return Ref(get()); }
    T& leakRef()
    {
        T& object = *checked();
        m_pointee = nullptr;
        return object;
    }
    void swap(Ref& other) noexcept { std::swap(m_pointee, other.m_pointee); }

private:
    T* checked() const
    {
        STD_COMPAT_ASSERT(m_pointee, "use of a moved-from Ref");
        return m_pointee;
    }
    T* m_pointee;
};

template<typename T> Ref(T&) -> Ref<T>;

template<typename T> inline Ref<T> adoptRef(T& object) { return Ref<T>(object, AdoptTag { }); }

// RefPtr<T>: owns one reference, or is null.
template<typename T>
class RefPtr {
public:
    using ValueType = T;

    constexpr RefPtr() noexcept = default;
    constexpr RefPtr(std::nullptr_t) noexcept { }
    RefPtr(T* p) : m_pointee(p)
    {
        if (m_pointee)
            m_pointee->ref();
    }
    RefPtr(T* p, AdoptTag) noexcept : m_pointee(p) { }
    RefPtr(const RefPtr& other) : RefPtr(other.m_pointee) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    RefPtr(const RefPtr<U>& other) : RefPtr(other.get()) { }
    RefPtr(RefPtr&& other) noexcept : m_pointee(other.leakRef()) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    RefPtr(RefPtr<U>&& other) noexcept : m_pointee(other.leakRef()) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    RefPtr(const Ref<U>& other) : RefPtr(other.ptr()) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    RefPtr(Ref<U>&& other) noexcept : m_pointee(&other.leakRef()) { }
    ~RefPtr()
    {
        if (T* p = std::exchange(m_pointee, nullptr))
            p->deref();
    }

    RefPtr& operator=(const RefPtr& other)
    {
        RefPtr(other).swap(*this);
        return *this;
    }
    RefPtr& operator=(RefPtr&& other) noexcept
    {
        RefPtr(std::move(other)).swap(*this);
        return *this;
    }
    RefPtr& operator=(T* p)
    {
        RefPtr(p).swap(*this);
        return *this;
    }
    RefPtr& operator=(std::nullptr_t)
    {
        RefPtr().swap(*this);
        return *this;
    }
    template<typename U> RefPtr& operator=(Ref<U>&& other)
    {
        RefPtr(std::move(other)).swap(*this);
        return *this;
    }

    T* get() const noexcept { return m_pointee; }
    T* operator->() const
    {
        STD_COMPAT_ASSERT(m_pointee, "null RefPtr dereference");
        return m_pointee;
    }
    T& operator*() const
    {
        STD_COMPAT_ASSERT(m_pointee, "null RefPtr dereference");
        return *m_pointee;
    }
    explicit operator bool() const noexcept { return m_pointee; }
    bool operator!() const noexcept { return !m_pointee; }

    T* leakRef() noexcept { return std::exchange(m_pointee, nullptr); }
    Ref<T> releaseNonNull()
    {
        STD_COMPAT_RELEASE_ASSERT(m_pointee, "releaseNonNull on a null RefPtr");
        return Ref<T>(*leakRef(), AdoptTag { });
    }
    RefPtr copyRef() const { return RefPtr(m_pointee); }
    void swap(RefPtr& other) noexcept { std::swap(m_pointee, other.m_pointee); }

private:
    T* m_pointee { nullptr };
};

template<typename T> RefPtr(T*) -> RefPtr<T>;

template<typename T> inline RefPtr<T> adoptRef(T* p) { return RefPtr<T>(p, AdoptTag { }); }

template<typename T, typename U> inline bool operator==(const RefPtr<T>& a, const RefPtr<U>& b) { return a.get() == b.get(); }
template<typename T, typename U> inline bool operator!=(const RefPtr<T>& a, const RefPtr<U>& b) { return a.get() != b.get(); }
template<typename T, typename U> inline bool operator==(const RefPtr<T>& a, U* b) { return a.get() == b; }
template<typename T, typename U> inline bool operator!=(const RefPtr<T>& a, U* b) { return a.get() != b; }
template<typename T, typename U> inline bool operator==(T* a, const RefPtr<U>& b) { return a == b.get(); }
template<typename T, typename U> inline bool operator!=(T* a, const RefPtr<U>& b) { return a != b.get(); }
template<typename T> inline bool operator==(const RefPtr<T>& a, std::nullptr_t) { return !a.get(); }
template<typename T> inline bool operator!=(const RefPtr<T>& a, std::nullptr_t) { return a.get(); }
template<typename T> inline bool operator==(std::nullptr_t, const RefPtr<T>& a) { return !a.get(); }
template<typename T> inline bool operator!=(std::nullptr_t, const RefPtr<T>& a) { return a.get(); }
template<typename T, typename U> inline bool operator==(const Ref<T>& a, const Ref<U>& b) { return a.ptr() == b.ptr(); }
template<typename T, typename U> inline bool operator!=(const Ref<T>& a, const Ref<U>& b) { return a.ptr() != b.ptr(); }
template<typename T, typename U> inline bool operator==(const Ref<T>& a, U* b) { return a.ptr() == b; }
template<typename T, typename U> inline bool operator!=(const Ref<T>& a, U* b) { return a.ptr() != b; }

// ========================================================= UniqueRef ===

template<typename T>
class UniqueRef {
public:
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    UniqueRef(UniqueRef<U>&& other) : m_pointee(other.moveToUniquePtr()) { }
    UniqueRef(UniqueRef&&) noexcept = default;
    UniqueRef& operator=(UniqueRef&&) noexcept = default;

    T& get() const { return *checked(); }
    T* ptr() const { return checked(); }
    T* operator->() const { return checked(); }
    T& operator*() const { return *checked(); }
    operator T&() const { return *checked(); }

    std::unique_ptr<T> moveToUniquePtr() { return std::move(m_pointee); }

    // Prefer makeUniqueRef(); the argument must not be null.
    static UniqueRef fromNonNull(std::unique_ptr<T>&& p)
    {
        STD_COMPAT_RELEASE_ASSERT(p, "UniqueRef from a null pointer");
        return UniqueRef(std::move(p));
    }

private:
    explicit UniqueRef(std::unique_ptr<T>&& p) : m_pointee(std::move(p)) { }
    T* checked() const
    {
        STD_COMPAT_ASSERT(m_pointee, "use of a moved-from UniqueRef");
        return m_pointee.get();
    }
    std::unique_ptr<T> m_pointee;
};

template<typename T, typename... Args>
inline UniqueRef<T> makeUniqueRef(Args&&... args)
{
    return UniqueRef<T>::fromNonNull(std::make_unique<T>(std::forward<Args>(args)...));
}

template<typename T>
inline UniqueRef<T> makeUniqueRefFromNonNullUniquePtr(std::unique_ptr<T>&& p)
{
    return UniqueRef<T>::fromNonNull(std::move(p));
}

// =========================================================== WeakPtr ===
// An object becomes weakly referenceable by deriving from CanMakeWeakPtr<T>
// (or by owning a WeakPtrFactory<T> and exposing weakPtrFactory()). All
// WeakPtrs share one small control block holding a raw pointer, which the
// factory clears when it is destroyed. Like WTF, this is not thread-safe:
// create, test and destroy on one thread.

template<typename> class WeakPtr;

namespace detail {
struct WeakControl {
    explicit WeakControl(void* object) : object(object) { }
    void* object;
};

template<typename T, typename = void> struct WeakValueTypeOf { using Type = T; };
template<typename T> struct WeakValueTypeOf<T, std::void_t<typename T::WeakValueType>> { using Type = typename T::WeakValueType; };
} // namespace detail

template<typename T>
class WeakPtrFactory {
public:
    WeakPtrFactory() = default;
    WeakPtrFactory(const WeakPtrFactory&) = delete;
    WeakPtrFactory& operator=(const WeakPtrFactory&) = delete;
    ~WeakPtrFactory() { revokeAll(); }

    template<typename U> WeakPtr<U> createWeakPtr(U& object) const
    {
        ensureControl(object);
        return WeakPtr<U>(m_control);
    }

    // Makes every existing WeakPtr null; later createWeakPtr calls work again.
    void revokeAll()
    {
        if (m_control) {
            m_control->object = nullptr;
            m_control.reset();
        }
    }

private:
    template<typename U> void ensureControl(U& object) const
    {
        if (!m_control) {
            T& owner = object; // U must derive from (or be) T
            m_control = std::make_shared<detail::WeakControl>(static_cast<void*>(std::addressof(owner)));
        }
    }

    mutable std::shared_ptr<detail::WeakControl> m_control;
};

template<typename T>
class CanMakeWeakPtr {
public:
    using WeakValueType = T;
    const WeakPtrFactory<T>& weakPtrFactory() const { return m_weakPtrFactory; }
    WeakPtrFactory<T>& weakPtrFactory() { return m_weakPtrFactory; }

protected:
    CanMakeWeakPtr() = default;
    // A copied object gets its own, empty factory: weak pointers never move.
    CanMakeWeakPtr(const CanMakeWeakPtr&) { }
    CanMakeWeakPtr& operator=(const CanMakeWeakPtr&) { return *this; }
    ~CanMakeWeakPtr() = default;

private:
    WeakPtrFactory<T> m_weakPtrFactory;
};

template<typename T>
class WeakPtr {
public:
    WeakPtr() = default;
    WeakPtr(std::nullptr_t) { }

    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    WeakPtr(const U* object)
    {
        if (object)
            m_control = object->weakPtrFactory().createWeakPtr(*const_cast<U*>(object)).m_control;
    }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    WeakPtr(const U& object) : WeakPtr(std::addressof(object)) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    WeakPtr(const Ref<U>& object) : WeakPtr(object.ptr()) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    WeakPtr(const RefPtr<U>& object) : WeakPtr(object.get()) { }
    template<typename U, typename = std::enable_if_t<std::is_convertible<U*, T*>::value>>
    WeakPtr(const WeakPtr<U>& other) : m_control(other.m_control) { }

    T* get() const
    {
        if (!m_control || !m_control->object)
            return nullptr;
        using Owner = typename detail::WeakValueTypeOf<T>::Type;
        return static_cast<T*>(static_cast<Owner*>(m_control->object));
    }
    T* operator->() const
    {
        T* p = get();
        STD_COMPAT_ASSERT(p, "dereference of a null WeakPtr");
        return p;
    }
    T& operator*() const { return *operator->(); }
    explicit operator bool() const { return get() != nullptr; }
    bool operator!() const { return get() == nullptr; }
    void clear() { m_control.reset(); }

private:
    template<typename> friend class WeakPtr;
    template<typename> friend class WeakPtrFactory;
    explicit WeakPtr(std::shared_ptr<detail::WeakControl> control) : m_control(std::move(control)) { }

    std::shared_ptr<detail::WeakControl> m_control;
};

template<typename T, typename U> inline bool operator==(const WeakPtr<T>& a, const WeakPtr<U>& b) { return a.get() == b.get(); }
template<typename T, typename U> inline bool operator!=(const WeakPtr<T>& a, const WeakPtr<U>& b) { return a.get() != b.get(); }
template<typename T, typename U> inline bool operator==(const WeakPtr<T>& a, U* b) { return a.get() == b; }
template<typename T, typename U> inline bool operator!=(const WeakPtr<T>& a, U* b) { return a.get() != b; }

// ========================================================= atomics ===

template<typename T>
struct Atomic {
    Atomic() = default;
    constexpr Atomic(T initial) : value(initial) { }

    T load(std::memory_order ordering = std::memory_order_seq_cst) const { return value.load(ordering); }
    T loadRelaxed() const { return value.load(std::memory_order_relaxed); }
    void store(T desired, std::memory_order ordering = std::memory_order_seq_cst) { value.store(desired, ordering); }
    void storeRelaxed(T desired) { value.store(desired, std::memory_order_relaxed); }

    // True if the value was `expected` and is now `desired` (may fail spuriously).
    bool compareExchangeWeak(T expected, T desired, std::memory_order ordering = std::memory_order_seq_cst)
    {
        return value.compare_exchange_weak(expected, desired, ordering);
    }
    // Returns the value seen before the operation (equals `expected` on success).
    T compareExchangeStrong(T expected, T desired, std::memory_order ordering = std::memory_order_seq_cst)
    {
        value.compare_exchange_strong(expected, desired, ordering);
        return expected;
    }
    T exchange(T desired, std::memory_order ordering = std::memory_order_seq_cst) { return value.exchange(desired, ordering); }
    template<typename U> T exchangeAdd(U operand, std::memory_order ordering = std::memory_order_seq_cst) { return value.fetch_add(operand, ordering); }
    template<typename U> T exchangeSub(U operand, std::memory_order ordering = std::memory_order_seq_cst) { return value.fetch_sub(operand, ordering); }
    template<typename U> T exchangeAnd(U operand, std::memory_order ordering = std::memory_order_seq_cst) { return value.fetch_and(operand, ordering); }
    template<typename U> T exchangeOr(U operand, std::memory_order ordering = std::memory_order_seq_cst) { return value.fetch_or(operand, ordering); }
    template<typename U> T exchangeXor(U operand, std::memory_order ordering = std::memory_order_seq_cst) { return value.fetch_xor(operand, ordering); }

    // Repeats `func(T& candidate) -> bool` until the compare-exchange succeeds.
    // Returns false (and changes nothing) as soon as func returns false.
    template<typename Func> bool transaction(const Func& func, std::memory_order ordering = std::memory_order_seq_cst)
    {
        T current = value.load(std::memory_order_relaxed);
        for (;;) {
            T candidate = current;
            if (!func(candidate))
                return false;
            if (value.compare_exchange_weak(current, candidate, ordering, std::memory_order_relaxed))
                return true;
        }
    }

    std::atomic<T> value;
};

// Fences. Each is at least as strong as the ordering its name asks for.
inline void compilerFence() { std::atomic_signal_fence(std::memory_order_seq_cst); }
inline void loadLoadFence() { std::atomic_thread_fence(std::memory_order_acquire); }
inline void loadStoreFence() { std::atomic_thread_fence(std::memory_order_acquire); }
inline void storeStoreFence() { std::atomic_thread_fence(std::memory_order_release); }
inline void storeLoadFence()
{
    std::atomic_thread_fence(std::memory_order_seq_cst);
}
inline void memoryBarrierAfterLock() { std::atomic_thread_fence(std::memory_order_acquire); }
inline void memoryBarrierBeforeUnlock() { std::atomic_thread_fence(std::memory_order_release); }

// ================================================= locks and threads ===

// Lock: std::mutex plus a "held" flag for diagnostics. Satisfies Lockable, so
// it works with std::unique_lock, std::scoped_lock and Condition below.
class Lock {
public:
    Lock() = default;
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

    void lock()
    {
        m_mutex.lock();
        m_held.store(true, std::memory_order_relaxed);
    }
    bool tryLock()
    {
        if (!m_mutex.try_lock())
            return false;
        m_held.store(true, std::memory_order_relaxed);
        return true;
    }
    bool try_lock() { return tryLock(); }
    void unlock()
    {
        m_held.store(false, std::memory_order_relaxed);
        m_mutex.unlock();
    }
    // Diagnostic only: says the lock is held by some thread, not which one.
    bool isHeld() const { return m_held.load(std::memory_order_relaxed); }
    bool isLocked() const { return isHeld(); }

private:
    std::mutex m_mutex;
    std::atomic<bool> m_held { false };
};

struct AdoptLockTag { };
constexpr AdoptLockTag AdoptLock { };

template<typename T>
class Locker {
public:
    explicit Locker(T& target) : m_target(std::addressof(target)) { m_target->lock(); }
    explicit Locker(T* target) : m_target(target)
    {
        if (m_target)
            m_target->lock();
    }
    Locker(AdoptLockTag, T& target) : m_target(std::addressof(target)) { }
    Locker(Locker&& other) noexcept : m_target(std::exchange(other.m_target, nullptr)) { }
    Locker& operator=(Locker&& other) noexcept
    {
        if (this != &other) {
            release();
            m_target = std::exchange(other.m_target, nullptr);
        }
        return *this;
    }
    Locker(const Locker&) = delete;
    Locker& operator=(const Locker&) = delete;
    ~Locker() { release(); }

    void unlockEarly()
    {
        STD_COMPAT_ASSERT(m_target, "unlockEarly on an empty Locker");
        release();
    }
    T* lockable() const { return m_target; }

private:
    void release()
    {
        if (T* l = std::exchange(m_target, nullptr))
            l->unlock();
    }
    T* m_target;
};

template<typename T> Locker(T&) -> Locker<T>;
template<typename T> Locker(T*) -> Locker<T>;
template<typename T> Locker(AdoptLockTag, T&) -> Locker<T>;

// Condition waits on a Lock that the caller holds. Unlike WTF::Condition,
// plain wait() can wake spuriously: prefer the predicate forms.
class Condition {
public:
    void wait(Lock& held) { m_cv.wait(held); }
    template<typename Predicate> void wait(Lock& lock, Predicate predicate) { m_cv.wait(lock, predicate); }

    // Return false on timeout (predicate forms: the predicate's final value).
    template<typename Rep, typename Period>
    bool waitFor(Lock& lock, std::chrono::duration<Rep, Period> timeout)
    {
        return m_cv.wait_for(lock, timeout) == std::cv_status::no_timeout;
    }
    template<typename Rep, typename Period, typename Predicate>
    bool waitFor(Lock& lock, std::chrono::duration<Rep, Period> timeout, Predicate predicate)
    {
        return m_cv.wait_for(lock, timeout, predicate);
    }
    template<typename Clock, typename Duration>
    bool waitUntil(Lock& lock, std::chrono::time_point<Clock, Duration> deadline)
    {
        return m_cv.wait_until(lock, deadline) == std::cv_status::no_timeout;
    }
    template<typename Clock, typename Duration, typename Predicate>
    bool waitUntil(Lock& lock, std::chrono::time_point<Clock, Duration> deadline, Predicate predicate)
    {
        return m_cv.wait_until(lock, deadline, predicate);
    }

    void notifyOne() { m_cv.notify_one(); }
    void notifyAll() { m_cv.notify_all(); }

private:
    std::condition_variable_any m_cv;
};

namespace detail {
inline std::atomic<bool>& mainThreadInitialized()
{
    static std::atomic<bool> flag { false };
    return flag;
}
inline std::thread::id& mainThreadId()
{
    static std::thread::id id;
    return id;
}
} // namespace detail

// Call once from the main thread before any other thread starts.
inline void initializeMainThread()
{
    detail::mainThreadId() = std::this_thread::get_id();
    detail::mainThreadInitialized().store(true, std::memory_order_release);
}

inline bool isMainThread()
{
    STD_COMPAT_ASSERT(detail::mainThreadInitialized().load(std::memory_order_acquire), "initializeMainThread() was not called");
    return std::this_thread::get_id() == detail::mainThreadId();
}

// Starts a thread running `entry`. On Linux the thread gets `name`
// (truncated to 15 bytes, the kernel limit). The caller must join or detach.
inline std::thread createThread(const char* name, Function<void()>&& entry)
{
    std::string threadName = name ? name : "";
    return std::thread([threadName = std::move(threadName), entry = std::move(entry)]() mutable {
#if defined(__linux__) && defined(__GLIBC__)
        if (!threadName.empty())
            pthread_setname_np(pthread_self(), threadName.substr(0, 15).c_str());
#endif
        entry();
    });
}

// ================================================= checked arithmetic ===

struct CrashOnOverflow {
    static constexpr bool hasOverflowed() { return false; }
    [[noreturn]] static void overflowed() { ::std_compat::detail::fatal(__FILE__, __LINE__, "integer overflow"); }
    [[noreturn]] static void crash() { ::std_compat::detail::fatal(__FILE__, __LINE__, "integer overflow"); }

protected:
    void clearOverflow() { }
};

struct RecordOverflow {
    bool hasOverflowed() const { return m_didOverflow; }
    void overflowed() { m_didOverflow = true; }
    [[noreturn]] static void crash() { ::std_compat::detail::fatal(__FILE__, __LINE__, "use of an overflowed Checked value"); }

protected:
    void clearOverflow() { m_didOverflow = false; }

private:
    bool m_didOverflow { false };
};

enum class CheckedState { DidOverflow, DidNotOverflow };

template<typename T, typename OverflowHandler = CrashOnOverflow>
class Checked : public OverflowHandler {
    static_assert(std::is_integral<T>::value && !std::is_same<T, bool>::value, "Checked needs an integer type");

    template<typename U> static bool fits(U v, T& out) { return !__builtin_add_overflow(v, 0, &out); }

public:
    Checked() = default;
    template<typename U, typename = std::enable_if_t<std::is_integral<U>::value>>
    Checked(U v)
    {
        if (!fits(v, m_value))
            this->overflowed();
    }
    template<typename U, typename H>
    Checked(const Checked<U, H>& other)
    {
        if (other.hasOverflowed() || !fits(other.unsafeGet(), m_value))
            this->overflowed();
    }

    template<typename U> Checked& operator+=(U rhs) { return apply(rhs, [](T a, auto b, T* r) { return __builtin_add_overflow(a, b, r); }); }
    template<typename U> Checked& operator-=(U rhs) { return apply(rhs, [](T a, auto b, T* r) { return __builtin_sub_overflow(a, b, r); }); }
    template<typename U> Checked& operator*=(U rhs) { return apply(rhs, [](T a, auto b, T* r) { return __builtin_mul_overflow(a, b, r); }); }
    Checked& operator++() { return *this += 1; }
    Checked& operator--() { return *this -= 1; }
    Checked operator++(int)
    {
        Checked old = *this;
        *this += 1;
        return old;
    }
    Checked operator--(int)
    {
        Checked old = *this;
        *this -= 1;
        return old;
    }

    // These abort if an overflow was recorded.
    template<typename U = T> U value() const
    {
        if (this->hasOverflowed())
            OverflowHandler::crash();
        return static_cast<U>(m_value);
    }
    operator T() const { return value(); }
    explicit operator bool() const { return value() != 0; }
    bool operator!() const { return value() == 0; }

    CheckedState safeGet(T& out) const
    {
        if (this->hasOverflowed())
            return CheckedState::DidOverflow;
        out = m_value;
        return CheckedState::DidNotOverflow;
    }
    T unsafeGet() const { return m_value; }

private:
    template<typename U, typename Op> Checked& apply(U rhs, Op op)
    {
        if constexpr (std::is_integral<U>::value) {
            if (this->hasOverflowed() || op(m_value, rhs, &m_value))
                this->overflowed();
        } else {
            if (this->hasOverflowed() || rhs.hasOverflowed() || op(m_value, rhs.unsafeGet(), &m_value))
                this->overflowed();
        }
        return *this;
    }

    T m_value { 0 };
};

template<typename T, typename H, typename U> inline Checked<T, H> operator+(Checked<T, H> a, U b) { return a += b; }
template<typename T, typename H, typename U> inline Checked<T, H> operator-(Checked<T, H> a, U b) { return a -= b; }
template<typename T, typename H, typename U> inline Checked<T, H> operator*(Checked<T, H> a, U b) { return a *= b; }
template<typename U, typename T, typename H, typename = std::enable_if_t<std::is_integral<U>::value>>
inline Checked<T, H> operator+(U a, Checked<T, H> b) { return Checked<T, H>(a) += b; }
template<typename U, typename T, typename H, typename = std::enable_if_t<std::is_integral<U>::value>>
inline Checked<T, H> operator-(U a, Checked<T, H> b) { return Checked<T, H>(a) -= b; }
template<typename U, typename T, typename H, typename = std::enable_if_t<std::is_integral<U>::value>>
inline Checked<T, H> operator*(U a, Checked<T, H> b) { return Checked<T, H>(a) *= b; }

using CheckedInt8 = Checked<int8_t, RecordOverflow>;
using CheckedUint8 = Checked<uint8_t, RecordOverflow>;
using CheckedInt16 = Checked<int16_t, RecordOverflow>;
using CheckedUint16 = Checked<uint16_t, RecordOverflow>;
using CheckedInt32 = Checked<int32_t, RecordOverflow>;
using CheckedUint32 = Checked<uint32_t, RecordOverflow>;
using CheckedInt64 = Checked<int64_t, RecordOverflow>;
using CheckedUint64 = Checked<uint64_t, RecordOverflow>;
using CheckedSize = Checked<size_t, RecordOverflow>;

template<typename T, typename U> inline bool isInBounds(U value)
{
    T unused;
    return !__builtin_add_overflow(value, 0, &unused);
}
template<typename T, typename A, typename B> inline bool sumOverflows(A a, B b)
{
    T unused;
    return __builtin_add_overflow(a, b, &unused);
}
template<typename T, typename A, typename B> inline bool productOverflows(A a, B b)
{
    T unused;
    return __builtin_mul_overflow(a, b, &unused);
}

// ========================================================== Vector ===
// std::vector plus WTF method names. The extra template parameters are
// accepted for source compatibility and ignored: there is no inline buffer
// (inlineCapacity) and allocation failure aborts (std::bad_alloc, or abort
// with -fno-exceptions).

template<typename T, size_t inlineCapacity = 0, typename OverflowHandler = CrashOnOverflow, size_t minCapacity = 16, typename Malloc = FastMalloc>
class Vector : public std::vector<T> {
    using Base = std::vector<T>;

public:
    using Base::Base;
    using Base::insert;
    using ValueType = T;

    Vector() = default;
    Vector(const Base& other) : Base(other) { }
    Vector(Base&& other) noexcept : Base(std::move(other)) { }

    bool isEmpty() const { return this->empty(); }

    // Bounds-checked like WTF: aborts instead of throwing std::out_of_range.
    T& at(size_t i)
    {
        STD_COMPAT_RELEASE_ASSERT(i < this->size(), "Vector index out of range");
        return (*this)[i];
    }
    const T& at(size_t i) const
    {
        STD_COMPAT_RELEASE_ASSERT(i < this->size(), "Vector index out of range");
        return (*this)[i];
    }

    T& first()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty(), "first() on an empty Vector");
        return this->front();
    }
    const T& first() const
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty(), "first() on an empty Vector");
        return this->front();
    }
    T& last()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty(), "last() on an empty Vector");
        return this->back();
    }
    const T& last() const
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty(), "last() on an empty Vector");
        return this->back();
    }

    template<typename U> void append(U&& value) { this->push_back(std::forward<U>(value)); }
    template<typename U> void append(const U* data, size_t count) { Base::insert(this->end(), data, data + count); }
    template<typename U> void uncheckedAppend(U&& value) { this->push_back(std::forward<U>(value)); }
    template<typename... A> T& constructAndAppend(A&&... args) { return this->emplace_back(std::forward<A>(args)...); }
    template<typename Range> void appendRange(const Range& range) { Base::insert(this->end(), std::begin(range), std::end(range)); }
    template<typename Iterator> void appendRange(Iterator begin, Iterator end) { Base::insert(this->end(), begin, end); }
    template<typename U, size_t c, typename O, size_t m, typename M>
    void appendVector(const Vector<U, c, O, m, M>& other) { Base::insert(this->end(), other.begin(), other.end()); }

    template<typename U> void insert(size_t position, U&& value)
    {
        STD_COMPAT_RELEASE_ASSERT(position <= this->size());
        Base::insert(this->begin() + static_cast<std::ptrdiff_t>(position), std::forward<U>(value));
    }
    template<typename U> void insert(size_t position, const U* data, size_t count)
    {
        STD_COMPAT_RELEASE_ASSERT(position <= this->size());
        Base::insert(this->begin() + static_cast<std::ptrdiff_t>(position), data, data + count);
    }

    void remove(size_t position) { remove(position, 1); }
    void remove(size_t position, size_t count)
    {
        STD_COMPAT_RELEASE_ASSERT(position <= this->size() && count <= this->size() - position);
        auto begin = this->begin() + static_cast<std::ptrdiff_t>(position);
        this->erase(begin, begin + static_cast<std::ptrdiff_t>(count));
    }
    void removeLast()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        this->pop_back();
    }
    T takeLast()
    {
        T value = std::move(last());
        this->pop_back();
        return value;
    }
    T takeFirst()
    {
        T value = std::move(first());
        this->erase(this->begin());
        return value;
    }

    void reserveCapacity(size_t n) { this->reserve(n); }
    void reserveInitialCapacity(size_t n) { this->reserve(n); }
    void grow(size_t n)
    {
        STD_COMPAT_ASSERT(n >= this->size());
        this->resize(n);
    }
    void shrink(size_t n)
    {
        STD_COMPAT_ASSERT(n <= this->size());
        this->resize(n);
    }
    void shrinkToFit() { this->shrink_to_fit(); }
    void fill(const T& value, size_t n) { this->assign(n, value); }
    void fill(const T& value) { std::fill(this->begin(), this->end(), value); }

    template<typename U> size_t find(const U& value) const
    {
        auto it = std::find(this->begin(), this->end(), value);
        return it == this->end() ? notFound : static_cast<size_t>(it - this->begin());
    }
    template<typename U> size_t reverseFind(const U& value) const
    {
        for (size_t i = this->size(); i > 0; --i) {
            if ((*this)[i - 1] == value)
                return i - 1;
        }
        return notFound;
    }
    template<typename Matcher> size_t findIf(const Matcher& matches) const
    {
        auto it = std::find_if(this->begin(), this->end(), matches);
        return it == this->end() ? notFound : static_cast<size_t>(it - this->begin());
    }
    template<typename Matcher> size_t findMatching(const Matcher& matches) const { return findIf(matches); }
    template<typename U> bool contains(const U& value) const { return find(value) != notFound; }
    template<typename Matcher> bool containsIf(const Matcher& matches) const { return findIf(matches) != notFound; }

    template<typename U> bool removeFirst(const U& value)
    {
        return removeFirstMatching([&](const T& item) { return item == value; });
    }
    template<typename Matcher> bool removeFirstMatching(const Matcher& matches, size_t startIndex = 0)
    {
        for (size_t i = startIndex; i < this->size(); ++i) {
            if (matches((*this)[i])) {
                remove(i);
                return true;
            }
        }
        return false;
    }
    template<typename U> unsigned removeAll(const U& value)
    {
        return removeAllMatching([&](const T& item) { return item == value; });
    }
    template<typename Matcher> unsigned removeAllMatching(const Matcher& matches, size_t startIndex = 0)
    {
        if (startIndex >= this->size())
            return 0;
        auto first = this->begin() + static_cast<std::ptrdiff_t>(startIndex);
        auto newEnd = std::remove_if(first, this->end(), matches);
        auto removed = static_cast<unsigned>(this->end() - newEnd);
        this->erase(newEnd, this->end());
        return removed;
    }

    Vector isolatedCopy() const { return *this; }
};

template<typename Container, typename Mapper>
inline auto map(const Container& container, Mapper&& mapper)
{
    using Result = std::decay_t<decltype(mapper(*std::begin(container)))>;
    Vector<Result> result;
    result.reserve(static_cast<size_t>(std::distance(std::begin(container), std::end(container))));
    for (const auto& item : container)
        result.append(mapper(item));
    return result;
}

template<typename Range>
inline auto copyToVector(const Range& range)
{
    using Item = std::decay_t<decltype(*std::begin(range))>;
    Vector<Item> result;
    for (const auto& item : range)
        result.append(item);
    return result;
}

// =========================================================== Deque ===

template<typename T, size_t ignoredInlineCapacity = 0>
class Deque : public std::deque<T> {
    using Base = std::deque<T>;

public:
    using Base::Base;

    bool isEmpty() const { return this->empty(); }
    template<typename U> void append(U&& value) { this->push_back(std::forward<U>(value)); }
    template<typename U> void prepend(U&& value) { this->push_front(std::forward<U>(value)); }
    T& first()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        return this->front();
    }
    const T& first() const
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        return this->front();
    }
    T& last()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        return this->back();
    }
    const T& last() const
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        return this->back();
    }
    void removeFirst()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        this->pop_front();
    }
    void removeLast()
    {
        STD_COMPAT_RELEASE_ASSERT(!this->empty());
        this->pop_back();
    }
    T takeFirst()
    {
        T value = std::move(first());
        this->pop_front();
        return value;
    }
    T takeLast()
    {
        T value = std::move(last());
        this->pop_back();
        return value;
    }
    template<typename Matcher> auto findIf(const Matcher& matches) { return std::find_if(this->begin(), this->end(), matches); }
    template<typename U> bool contains(const U& value) const { return std::find(this->begin(), this->end(), value) != this->end(); }
};

// ====================================================== hash support ===

namespace detail {

template<typename H, typename K, typename = void> struct HasStaticHash : std::false_type { };
template<typename H, typename K>
struct HasStaticHash<H, K, std::void_t<decltype(H::hash(std::declval<const K&>()))>> : std::true_type { };
template<typename H, typename K, typename = void> struct HasStaticEqual : std::false_type { };
template<typename H, typename K>
struct HasStaticEqual<H, K, std::void_t<decltype(H::equal(std::declval<const K&>(), std::declval<const K&>()))>> : std::true_type { };

// Accepts either a std-style hash functor or a WTF-style struct with static
// hash()/equal() members, so HashMap<K, V, MyHash> keeps compiling.
template<typename K, typename H> struct HashAdapter {
    size_t operator()(const K& key) const
    {
        if constexpr (HasStaticHash<H, K>::value)
            return static_cast<size_t>(H::hash(key));
        else
            return H {}(key);
    }
};
template<typename K, typename H> struct EqualAdapter {
    bool operator()(const K& a, const K& b) const
    {
        if constexpr (HasStaticEqual<H, K>::value)
            return H::equal(a, b);
        else
            return a == b;
    }
};

// What HashMap::get() returns: owning smart pointers are "peeked" as raw
// pointers, as WTF's HashTraits do (wtf/HashTraits.h PeekType).
template<typename V> struct MappedPeek {
    using Type = V;
    static Type peek(const V& v) { return v; }
    static Type missing() { return V(); }
};
template<typename T, typename D> struct MappedPeek<std::unique_ptr<T, D>> {
    using Type = T*;
    static Type peek(const std::unique_ptr<T, D>& v) { return v.get(); }
    static Type missing() { return nullptr; }
};
template<typename T> struct MappedPeek<RefPtr<T>> {
    using Type = T*;
    static Type peek(const RefPtr<T>& v) { return v.get(); }
    static Type missing() { return nullptr; }
};
template<typename T> struct MappedPeek<Ref<T>> {
    using Type = T*;
    static Type peek(const Ref<T>& v) { return v.ptr(); }
    static Type missing() { return nullptr; }
};
template<typename T> struct MappedPeek<UniqueRef<T>> {
    using Type = T*;
    static Type peek(const UniqueRef<T>& v) { return v.ptr(); }
    static Type missing() { return nullptr; }
};

// Iterator adapter used for keys() and values() ranges (no copies).
template<typename Iterator, bool keys>
class ProjectionIterator {
public:
    using iterator_category = std::forward_iterator_tag;
    using difference_type = std::ptrdiff_t;
    using reference = std::conditional_t<keys, decltype((std::declval<Iterator>()->first)), decltype((std::declval<Iterator>()->second))>;
    using value_type = std::remove_cv_t<std::remove_reference_t<reference>>;
    using pointer = std::remove_reference_t<reference>*;

    ProjectionIterator() = default;
    explicit ProjectionIterator(Iterator it) : m_it(it) { }
    reference operator*() const
    {
        if constexpr (keys)
            return m_it->first;
        else
            return m_it->second;
    }
    pointer operator->() const { return std::addressof(**this); }
    ProjectionIterator& operator++()
    {
        ++m_it;
        return *this;
    }
    ProjectionIterator operator++(int)
    {
        auto old = *this;
        ++m_it;
        return old;
    }
    bool operator==(const ProjectionIterator& other) const { return m_it == other.m_it; }
    bool operator!=(const ProjectionIterator& other) const { return m_it != other.m_it; }

private:
    Iterator m_it;
};

template<typename Iterator, bool keys>
class ProjectionRange {
public:
    using iterator = ProjectionIterator<Iterator, keys>;
    ProjectionRange(Iterator b, Iterator e, size_t n) : m_begin(b), m_end(e), m_size(n) { }
    iterator begin() const { return iterator(m_begin); }
    iterator end() const { return iterator(m_end); }
    size_t size() const { return m_size; }
    bool isEmpty() const { return !m_size; }

private:
    Iterator m_begin, m_end;
    size_t m_size;
};

} // namespace detail

template<typename T> using DefaultHash = std::hash<T>;
template<typename T> using IntHash = std::hash<T>;
template<typename T> using PtrHash = std::hash<T>;

// ========================================================== HashMap ===
// std::unordered_map with WTF method names. Differences: iteration yields
// std::pair (entry.first / entry.second, not entry.key / entry.value), and
// every key value is allowed (WTF reserves an empty and a deleted value,
// e.g. 0 and -1 for integers). The two traits parameters are ignored.

template<typename K, typename V, typename Hash = std::hash<K>, typename KeyTraits = void, typename MappedTraits = void>
class HashMap {
    using Map = std::unordered_map<K, V, detail::HashAdapter<K, Hash>, detail::EqualAdapter<K, Hash>>;
    using Peek = detail::MappedPeek<V>;

public:
    using KeyType = K;
    using MappedType = V;
    using iterator = typename Map::iterator;
    using const_iterator = typename Map::const_iterator;
    using MappedPeekType = typename Peek::Type;

    struct AddResult {
        typename Map::iterator iterator;
        bool isNewEntry;
    };

    HashMap() = default;
    HashMap(std::initializer_list<std::pair<const K, V>> list) : m_table(list) { }

    size_t size() const { return m_table.size(); }
    bool isEmpty() const { return m_table.empty(); }
    void clear() { m_table.clear(); }
    void swap(HashMap& other) { m_table.swap(other.m_table); }

    iterator begin() { return m_table.begin(); }
    iterator end() { return m_table.end(); }
    const_iterator begin() const { return m_table.begin(); }
    const_iterator end() const { return m_table.end(); }

    auto keys() const { return detail::ProjectionRange<const_iterator, true>(m_table.begin(), m_table.end(), m_table.size()); }
    auto values() { return detail::ProjectionRange<iterator, false>(m_table.begin(), m_table.end(), m_table.size()); }
    auto values() const { return detail::ProjectionRange<const_iterator, false>(m_table.begin(), m_table.end(), m_table.size()); }

    iterator find(const K& key) { return m_table.find(key); }
    const_iterator find(const K& key) const { return m_table.find(key); }
    bool contains(const K& key) const { return m_table.find(key) != m_table.end(); }

    // Smart-pointer values come back as raw pointers; missing keys give V()
    // (or nullptr for smart pointers).
    MappedPeekType get(const K& key) const
    {
        auto it = m_table.find(key);
        return it == m_table.end() ? Peek::missing() : Peek::peek(it->second);
    }
    std::optional<V> getOptional(const K& key) const
    {
        auto it = m_table.find(key);
        if (it == m_table.end())
            return std::nullopt;
        return it->second;
    }

    // add: inserts only when the key is absent. set: inserts or overwrites.
    template<typename KK, typename VV> AddResult add(KK&& key, VV&& value)
    {
        auto r = m_table.try_emplace(std::forward<KK>(key), std::forward<VV>(value));
        return { r.first, r.second };
    }
    template<typename KK, typename VV> AddResult set(KK&& key, VV&& value)
    {
        auto r = m_table.insert_or_assign(std::forward<KK>(key), std::forward<VV>(value));
        return { r.first, r.second };
    }
    // Calls functor() to make the value only when the key is absent.
    template<typename KK, typename Functor> AddResult ensure(KK&& key, Functor&& functor)
    {
        auto it = m_table.find(key);
        if (it != m_table.end())
            return { it, false };
        auto r = m_table.emplace(std::forward<KK>(key), functor());
        return { r.first, true };
    }

    bool remove(const K& key) { return m_table.erase(key) > 0; }
    bool remove(iterator it)
    {
        if (it == m_table.end())
            return false;
        m_table.erase(it);
        return true;
    }
    template<typename Predicate> bool removeIf(Predicate&& predicate)
    {
        bool removed = false;
        for (auto it = m_table.begin(); it != m_table.end();) {
            if (predicate(*it)) {
                it = m_table.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        return removed;
    }
    // Removes the entry and returns its value (V() when absent).
    V take(const K& key)
    {
        auto it = m_table.find(key);
        if (it == m_table.end())
            return V();
        V value = std::move(it->second);
        m_table.erase(it);
        return value;
    }

    bool operator==(const HashMap& other) const { return m_table == other.m_table; }
    bool operator!=(const HashMap& other) const { return m_table != other.m_table; }

    Map& underlying() { return m_table; }
    const Map& underlying() const { return m_table; }

private:
    Map m_table;
};

// ========================================================== HashSet ===

template<typename T, typename Hash = std::hash<T>, typename Traits = void>
class HashSet {
    using Set = std::unordered_set<T, detail::HashAdapter<T, Hash>, detail::EqualAdapter<T, Hash>>;

public:
    using ValueType = T;
    using iterator = typename Set::const_iterator;
    using const_iterator = typename Set::const_iterator;

    struct AddResult {
        typename Set::const_iterator iterator;
        bool isNewEntry;
    };

    HashSet() = default;
    HashSet(std::initializer_list<T> list) : m_items(list) { }

    size_t size() const { return m_items.size(); }
    bool isEmpty() const { return m_items.empty(); }
    void clear() { m_items.clear(); }
    void swap(HashSet& other) { m_items.swap(other.m_items); }
    const_iterator begin() const { return m_items.begin(); }
    const_iterator end() const { return m_items.end(); }

    template<typename U> AddResult add(U&& value)
    {
        auto r = m_items.insert(std::forward<U>(value));
        return { r.first, r.second };
    }
    template<typename Range> bool addAll(const Range& range)
    {
        bool added = false;
        for (const auto& item : range)
            added |= add(item).isNewEntry;
        return added;
    }
    bool contains(const T& value) const { return m_items.find(value) != m_items.end(); }
    const_iterator find(const T& value) const { return m_items.find(value); }
    bool remove(const T& value) { return m_items.erase(value) > 0; }
    bool remove(const_iterator it)
    {
        if (it == m_items.end())
            return false;
        m_items.erase(it);
        return true;
    }
    template<typename Predicate> bool removeIf(Predicate&& predicate)
    {
        bool removed = false;
        for (auto it = m_items.begin(); it != m_items.end();) {
            if (predicate(*it)) {
                it = m_items.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        return removed;
    }
    // Removes and returns the value (T() when absent).
    T take(const T& value)
    {
        auto it = m_items.find(value);
        if (it == m_items.end())
            return T();
        auto node = m_items.extract(it);
        return std::move(node.value());
    }
    T takeAny()
    {
        STD_COMPAT_RELEASE_ASSERT(!m_items.empty());
        auto node = m_items.extract(m_items.begin());
        return std::move(node.value());
    }

    bool operator==(const HashSet& other) const { return m_items == other.m_items; }
    bool operator!=(const HashSet& other) const { return m_items != other.m_items; }

    Set& underlying() { return m_items; }
    const Set& underlying() const { return m_items; }

private:
    Set m_items;
};

// ====================================================== ListHashSet ===
// Insertion-ordered set: a std::list for order plus an index of references
// into it (each value is stored once).

template<typename T, typename Hash = std::hash<T>>
class ListHashSet {
    using List = std::list<T>;
    struct RefHash {
        size_t operator()(std::reference_wrapper<const T> v) const { return detail::HashAdapter<T, Hash> {}(v.get()); }
    };
    struct RefEqual {
        bool operator()(std::reference_wrapper<const T> a, std::reference_wrapper<const T> b) const { return detail::EqualAdapter<T, Hash> {}(a.get(), b.get()); }
    };
    using Index = std::unordered_map<std::reference_wrapper<const T>, typename List::iterator, RefHash, RefEqual>;

public:
    using ValueType = T;
    using iterator = typename List::const_iterator;
    using const_iterator = typename List::const_iterator;

    struct AddResult {
        const_iterator iterator;
        bool isNewEntry;
    };

    ListHashSet() = default;
    ListHashSet(std::initializer_list<T> list)
    {
        for (const auto& v : list)
            add(v);
    }
    ListHashSet(const ListHashSet& other)
    {
        for (const auto& v : other)
            add(v);
    }
    ListHashSet& operator=(const ListHashSet& other)
    {
        if (this != &other) {
            clear();
            for (const auto& v : other)
                add(v);
        }
        return *this;
    }
    ListHashSet(ListHashSet&&) noexcept = default; // list nodes keep their addresses
    ListHashSet& operator=(ListHashSet&&) noexcept = default;

    size_t size() const { return m_list.size(); }
    bool isEmpty() const { return m_list.empty(); }
    void clear()
    {
        m_index.clear();
        m_list.clear();
    }
    const_iterator begin() const { return m_list.begin(); }
    const_iterator end() const { return m_list.end(); }

    const T& first() const
    {
        STD_COMPAT_RELEASE_ASSERT(!m_list.empty());
        return m_list.front();
    }
    const T& last() const
    {
        STD_COMPAT_RELEASE_ASSERT(!m_list.empty());
        return m_list.back();
    }

    bool contains(const T& value) const { return m_index.find(std::cref(value)) != m_index.end(); }
    const_iterator find(const T& value) const
    {
        auto it = m_index.find(std::cref(value));
        return it == m_index.end() ? m_list.end() : const_iterator(it->second);
    }

    template<typename U> AddResult add(U&& value) { return insertAt(m_list.end(), std::forward<U>(value)); }
    template<typename U> AddResult appendOrMoveToLast(U&& value) { return addOrMove(m_list.end(), std::forward<U>(value)); }
    template<typename U> AddResult prependOrMoveToFirst(U&& value) { return addOrMove(m_list.begin(), std::forward<U>(value)); }
    // Inserts before `before` (appends if `before` is not in the set).
    template<typename U> AddResult insertBefore(const T& before, U&& value)
    {
        auto it = m_index.find(std::cref(before));
        return insertAt(it == m_index.end() ? m_list.end() : it->second, std::forward<U>(value));
    }

    bool remove(const T& value)
    {
        auto it = m_index.find(std::cref(value));
        if (it == m_index.end())
            return false;
        auto listIt = it->second;
        m_index.erase(it);
        m_list.erase(listIt);
        return true;
    }
    bool remove(const_iterator position) { return position != m_list.end() && remove(*position); }
    void removeFirst() { remove(first()); }
    void removeLast() { remove(last()); }
    T takeFirst()
    {
        STD_COMPAT_RELEASE_ASSERT(!m_list.empty());
        m_index.erase(std::cref(m_list.front()));
        T value = std::move(m_list.front());
        m_list.pop_front();
        return value;
    }
    T takeLast()
    {
        STD_COMPAT_RELEASE_ASSERT(!m_list.empty());
        m_index.erase(std::cref(m_list.back()));
        T value = std::move(m_list.back());
        m_list.pop_back();
        return value;
    }

private:
    template<typename U> AddResult insertAt(typename List::iterator position, U&& value)
    {
        auto existing = m_index.find(std::cref(static_cast<const T&>(value)));
        if (existing != m_index.end())
            return { existing->second, false };
        auto it = m_list.insert(position, T(std::forward<U>(value)));
        m_index.emplace(std::cref(*it), it);
        return { it, true };
    }
    template<typename U> AddResult addOrMove(typename List::iterator position, U&& value)
    {
        auto existing = m_index.find(std::cref(static_cast<const T&>(value)));
        if (existing == m_index.end())
            return insertAt(position, std::forward<U>(value));
        m_list.splice(position, m_list, existing->second); // node (and reference) unchanged
        return { existing->second, false };
    }

    List m_list;
    Index m_index;
};

// =========================================================== strings ===

class String;
class StringView;
class AtomString;

// ASCIILiteral: a pointer to a string literal with static storage.
class ASCIILiteral {
public:
    static constexpr ASCIILiteral fromLiteralUnsafe(const char* text) { return ASCIILiteral(text); }
    static constexpr ASCIILiteral null() { return ASCIILiteral(nullptr); }

    constexpr const char* characters() const { return m_literal ? m_literal : nullptr; }
    constexpr size_t length() const { return m_literal ? std::char_traits<char>::length(m_literal) : 0; }
    constexpr bool isNull() const { return !m_literal; }
    constexpr std::string_view view() const { return m_literal ? std::string_view(m_literal) : std::string_view(); }
    constexpr operator std::string_view() const { return view(); }

private:
    constexpr explicit ASCIILiteral(const char* text) : m_literal(text) { }
    const char* m_literal;
};

namespace literals {
constexpr ASCIILiteral operator"" _s(const char* characters, size_t) { return ASCIILiteral::fromLiteralUnsafe(characters); }
} // namespace literals

// CString: an owned, NUL-terminated byte string, or null.
class CString {
public:
    CString() = default;
    CString(const char* s)
    {
        if (s)
            m_bytes = std::make_shared<const std::string>(s);
    }
    CString(const char* s, size_t n)
    {
        if (s)
            m_bytes = std::make_shared<const std::string>(s, n);
    }
    explicit CString(std::string s) : m_bytes(std::make_shared<const std::string>(std::move(s))) { }

    // nullptr for a null CString, like WTF's data().
    const char* data() const { return m_bytes ? m_bytes->c_str() : nullptr; }
    size_t length() const { return m_bytes ? m_bytes->size() : 0; }
    bool isNull() const { return !m_bytes; }
    std::string_view view() const { return m_bytes ? std::string_view(*m_bytes) : std::string_view(); }
    std::string toStdString() const { return m_bytes ? *m_bytes : std::string(); }

    friend bool operator==(const CString& a, const CString& b) { return a.isNull() == b.isNull() && a.view() == b.view(); }
    friend bool operator!=(const CString& a, const CString& b) { return !(a == b); }

private:
    std::shared_ptr<const std::string> m_bytes;
};

// String: immutable, shared UTF-8 text with a null state distinct from "".
// Copies share one buffer (atomic count, so copies may cross threads).
// length() and operator[] count UTF-8 bytes, not UTF-16 code units.
class String {
public:
    String() = default; // null

    // UTF-8 (or arbitrary bytes, stored unchanged). WTF treats const char*
    // as Latin-1; use String::fromLatin1() where that behaviour is needed.
    String(const char* utf8) : String(utf8 ? std::string_view(utf8) : std::string_view(), !utf8) { }
    String(const char* utf8, size_t length) : String(utf8 ? std::string_view(utf8, length) : std::string_view(), !utf8) { }
    String(std::string_view utf8) : String(utf8, false) { }
    String(const std::string& utf8) : String(std::string_view(utf8), false) { }
    String(std::string&& utf8) : m_text(utf8.empty() ? emptyImpl() : std::make_shared<const std::string>(std::move(utf8))) { }
    String(ASCIILiteral literal) : String(literal.view(), literal.isNull()) { }
    explicit String(const CString& cstring) : String(cstring.view(), cstring.isNull()) { }
    inline explicit String(StringView view);
    String(std::nullptr_t) = delete;

    static String fromUTF8(const char* s, size_t n) { return s ? fromUTF8(std::string_view(s, n)) : String(); }
    static String fromUTF8(const char* s) { return s ? fromUTF8(std::string_view(s)) : String(); }
    // Null String when the input is not valid UTF-8 (as WTF's fromUTF8).
    static String fromUTF8(std::string_view s) { return unicode::isValidUTF8(s) ? String(s) : String(); }
    static String fromUTF8ReplacingInvalidSequences(std::string_view s) { return String(unicode::replaceInvalidUTF8(s)); }
    static String fromLatin1(const char* s, size_t n) { return s ? String(unicode::latin1ToUTF8(s, n)) : String(); }
    static String fromLatin1(const char* s) { return s ? fromLatin1(s, std::strlen(s)) : String(); }
    static String fromUTF16(const char16_t* s, size_t n) { return s ? String(unicode::utf16ToUTF8(s, n)) : String(); }
    static String fromUTF16(std::u16string_view s) { return String(unicode::utf16ToUTF8(s.data(), s.size())); }

    template<typename N, typename = std::enable_if_t<std::is_arithmetic<N>::value && !std::is_same<N, bool>::value && !std::is_same<N, char>::value>>
    static String number(N value)
    {
        char buffer[64];
        size_t length;
        if constexpr (std::is_floating_point<N>::value)
            length = detail::formatShortest(value, buffer, sizeof(buffer));
        else
            length = detail::formatInteger(value, buffer, sizeof(buffer));
        return String(std::string_view(buffer, length));
    }

    bool isNull() const { return !m_text; }
    bool isEmpty() const { return !m_text || m_text->empty(); }
    size_t length() const { return m_text ? m_text->size() : 0; }
    char operator[](size_t index) const
    {
        STD_COMPAT_RELEASE_ASSERT(index < length(), "String index out of range");
        return (*m_text)[index];
    }
    bool isAllASCII() const
    {
        for (char c : view()) {
            if (!isASCII(c))
                return false;
        }
        return true;
    }

    std::string_view view() const { return m_text ? std::string_view(*m_text) : std::string_view(); }
    operator std::string_view() const { return view(); }
    const std::string& toStdString() const { return m_text ? *m_text : emptyStdString(); }
    // NUL-terminated bytes ("" for a null String); valid while this String lives.
    const char* utf8Data() const { return toStdString().c_str(); }
    CString utf8() const { return isNull() ? CString() : CString(toStdString()); }
    CString latin1() const { return isNull() ? CString() : CString(unicode::utf8ToLatin1(view())); }
    CString ascii() const
    {
        if (isNull())
            return CString();
        std::string out(view());
        for (char& c : out) {
            if (!isASCII(c))
                c = '?';
        }
        return CString(std::move(out));
    }
    std::u16string utf16() const { return unicode::utf8ToUTF16(view()); }

    size_t find(char c, size_t start = 0) const { return toIndex(view().find(c, start)); }
    size_t find(std::string_view s, size_t start = 0) const { return isNull() ? notFound : toIndex(view().find(s, start)); }
    size_t reverseFind(char c, size_t start = notFound) const { return toIndex(view().rfind(c, start)); }
    size_t reverseFind(std::string_view s, size_t start = notFound) const { return isNull() ? notFound : toIndex(view().rfind(s, start)); }
    size_t findIgnoringASCIICase(std::string_view s, size_t start = 0) const
    {
        std::string_view v = view();
        if (s.size() > v.size())
            return notFound;
        for (size_t i = start; i + s.size() <= v.size(); ++i) {
            if (equalIgnoringASCIICase(v.substr(i, s.size()), s))
                return i;
        }
        return notFound;
    }
    bool contains(char c) const { return find(c) != notFound; }
    bool contains(std::string_view s) const { return find(s) != notFound; }
    bool containsIgnoringASCIICase(std::string_view s) const { return findIgnoringASCIICase(s) != notFound; }
    bool startsWith(char c) const { return !isEmpty() && view().front() == c; }
    bool startsWith(std::string_view s) const { return view().substr(0, s.size()) == s; }
    bool endsWith(char c) const { return !isEmpty() && view().back() == c; }
    bool endsWith(std::string_view s) const { return view().size() >= s.size() && view().substr(view().size() - s.size()) == s; }
    bool startsWithIgnoringASCIICase(std::string_view s) const { return view().size() >= s.size() && equalIgnoringASCIICase(view().substr(0, s.size()), s); }
    bool endsWithIgnoringASCIICase(std::string_view s) const { return view().size() >= s.size() && equalIgnoringASCIICase(view().substr(view().size() - s.size()), s); }

    // Byte offsets; out-of-range values are clamped. Never splits by itself:
    // callers that cut inside a multi-byte character get invalid UTF-8.
    String substring(size_t position, size_t count = notFound) const
    {
        if (isNull())
            return String();
        if (position >= length())
            return String(std::string_view());
        return String(view().substr(position, count));
    }
    String left(size_t count) const { return substring(0, count); }
    String right(size_t count) const { return count >= length() ? *this : substring(length() - count); }

    String convertToASCIILowercase() const { return transformed(toASCIILower); }
    String convertToASCIIUppercase() const { return transformed(toASCIIUpper); }
    // ASCII white space only (WTF also strips Unicode white space).
    String stripWhiteSpace() const { return isNull() ? String() : String(trimASCIISpace(view())); }
    String simplifyWhiteSpace() const
    {
        if (isNull())
            return String();
        std::string out;
        bool pendingSpace = false;
        for (char c : trimASCIISpace(view())) {
            if (isASCIISpace(c)) {
                pendingSpace = true;
                continue;
            }
            if (pendingSpace)
                out.push_back(' ');
            pendingSpace = false;
            out.push_back(c);
        }
        return String(std::move(out));
    }

    Vector<String> split(char separator) const { return splitImpl(std::string_view(&separator, 1), false); }
    Vector<String> split(std::string_view separator) const { return splitImpl(separator, false); }
    Vector<String> splitAllowingEmptyEntries(char separator) const { return splitImpl(std::string_view(&separator, 1), true); }
    Vector<String> splitAllowingEmptyEntries(std::string_view separator) const { return splitImpl(separator, true); }

    // Mutators replace this String's buffer; other copies are unaffected.
    void append(std::string_view s)
    {
        if (s.empty() && !isNull())
            return;
        std::string out(view());
        out.append(s);
        *this = String(std::move(out));
    }
    void append(char c) { append(std::string_view(&c, 1)); }
    void insert(std::string_view s, size_t position)
    {
        std::string out(view());
        out.insert(std::min(position, out.size()), s);
        *this = String(std::move(out));
    }
    String& replace(char target, char replacement)
    {
        if (contains(target)) {
            std::string out(view());
            std::replace(out.begin(), out.end(), target, replacement);
            *this = String(std::move(out));
        }
        return *this;
    }
    String& replace(std::string_view target, std::string_view replacement)
    {
        if (target.empty() || !contains(target))
            return *this;
        std::string out;
        std::string_view v = view();
        size_t from = 0;
        for (size_t at; (at = v.find(target, from)) != std::string_view::npos; from = at + target.size()) {
            out.append(v.substr(from, at - from));
            out.append(replacement);
        }
        out.append(v.substr(from));
        *this = String(std::move(out));
        return *this;
    }
    void truncate(size_t newLength)
    {
        if (newLength < length())
            *this = String(view().substr(0, newLength));
    }
    void remove(size_t position, size_t count = 1)
    {
        if (position >= length())
            return;
        std::string out(view());
        out.erase(position, count);
        *this = String(std::move(out));
    }
    String removeCharacters(char c) const
    {
        std::string out;
        for (char x : view()) {
            if (x != c)
                out.push_back(x);
        }
        return isNull() ? String() : String(std::move(out));
    }

    // Whole-string parse after trimming ASCII white space.
    double toDouble(bool* ok = nullptr) const { return parseFloating<double>(ok); }
    float toFloat(bool* ok = nullptr) const { return parseFloating<float>(ok); }

    // Deep copy. Not needed for thread safety here (the count is atomic) but
    // kept so existing call sites compile.
    String isolatedCopy() const { return isNull() ? String() : String(std::string(view())); }

    size_t hash() const { return std::hash<std::string_view> {}(view()); }

    friend bool operator==(const String& a, const String& b) { return a.view() == b.view(); }
    friend bool operator!=(const String& a, const String& b) { return !(a == b); }
    friend bool operator<(const String& a, const String& b) { return a.view() < b.view(); }
    friend bool operator==(const String& a, const char* b) { return a.view() == (b ? std::string_view(b) : std::string_view()); }
    friend bool operator!=(const String& a, const char* b) { return !(a == b); }
    friend bool operator==(const char* a, const String& b) { return b == a; }
    friend bool operator!=(const char* a, const String& b) { return !(b == a); }
    friend bool operator==(const String& a, ASCIILiteral b) { return a.view() == b.view(); }
    friend bool operator!=(const String& a, ASCIILiteral b) { return !(a == b); }

private:
    String(std::string_view s, bool isNull)
    {
        if (!isNull)
            m_text = s.empty() ? emptyImpl() : std::make_shared<const std::string>(s);
    }

    static const std::shared_ptr<const std::string>& emptyImpl()
    {
        static const std::shared_ptr<const std::string> empty = std::make_shared<const std::string>();
        return empty;
    }
    static const std::string& emptyStdString() { return *emptyImpl(); }
    static size_t toIndex(size_t position) { return position == std::string_view::npos ? notFound : position; }

    template<typename F> String transformed(F transform) const
    {
        if (isNull())
            return String();
        std::string out(view());
        for (char& c : out)
            c = transform(c);
        return String(std::move(out));
    }

    Vector<String> splitImpl(std::string_view separator, bool allowEmpty) const
    {
        Vector<String> result;
        std::string_view v = view();
        if (separator.empty()) {
            if (!v.empty() || allowEmpty)
                result.append(*this);
            return result;
        }
        size_t from = 0;
        for (;;) {
            size_t at = v.find(separator, from);
            std::string_view piece = v.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from);
            if (allowEmpty || !piece.empty())
                result.append(String(piece));
            if (at == std::string_view::npos)
                break;
            from = at + separator.size();
        }
        return result;
    }

    template<typename F> F parseFloating(bool* ok) const
    {
        std::string text(trimASCIISpace(view()));
        if (ok)
            *ok = false;
        if (text.empty())
            return 0;
        char* end = nullptr;
        F value;
        if constexpr (std::is_same<F, float>::value)
            value = std::strtof(text.c_str(), &end);
        else
            value = std::strtod(text.c_str(), &end);
        if (end != text.c_str() + text.size())
            return 0;
        if (ok)
            *ok = true;
        return value;
    }

    std::shared_ptr<const std::string> m_text;
};

inline const String& emptyString()
{
    static const String empty { std::string_view() };
    return empty;
}

// StringView: non-owning view of UTF-8 text, with a null state. It must not
// outlive the String, buffer or literal it refers to.
class StringView {
public:
    constexpr StringView() = default;
    StringView(const String& s) : m_view(s.view()), m_isNull(s.isNull()) { }
    inline StringView(const AtomString&);
    StringView(const char* s) : m_view(s ? std::string_view(s) : std::string_view()), m_isNull(!s) { }
    constexpr StringView(const char* s, size_t n) : m_view(s, n), m_isNull(!s) { }
    constexpr StringView(std::string_view s) : m_view(s), m_isNull(false) { }
    StringView(const std::string& s) : m_view(s), m_isNull(false) { }
    constexpr StringView(ASCIILiteral literal) : m_view(literal.view()), m_isNull(literal.isNull()) { }
    StringView(const CString& s) : m_view(s.view()), m_isNull(s.isNull()) { }

    static constexpr StringView empty() { return StringView(std::string_view()); }

    constexpr bool isNull() const { return m_isNull; }
    constexpr bool isEmpty() const { return m_view.empty(); }
    constexpr size_t length() const { return m_view.size(); }
    char operator[](size_t i) const
    {
        STD_COMPAT_RELEASE_ASSERT(i < m_view.size(), "StringView index out of range");
        return m_view[i];
    }
    constexpr std::string_view view() const { return m_view; }
    constexpr operator std::string_view() const { return m_view; }
    auto begin() const { return m_view.begin(); }
    auto end() const { return m_view.end(); }

    StringView substring(size_t position, size_t count = notFound) const
    {
        if (position >= m_view.size())
            return empty();
        return StringView(m_view.substr(position, count));
    }
    size_t find(char c, size_t start = 0) const { return toIndex(m_view.find(c, start)); }
    size_t find(std::string_view s, size_t start = 0) const { return toIndex(m_view.find(s, start)); }
    size_t reverseFind(char c, size_t start = notFound) const { return toIndex(m_view.rfind(c, start)); }
    bool contains(char c) const { return find(c) != notFound; }
    bool contains(std::string_view s) const { return find(s) != notFound; }
    bool startsWith(std::string_view s) const { return m_view.substr(0, s.size()) == s; }
    bool endsWith(std::string_view s) const { return m_view.size() >= s.size() && m_view.substr(m_view.size() - s.size()) == s; }
    StringView stripLeadingAndTrailingMatchedCharacters(bool (*matches)(char)) const
    {
        size_t b = 0, e = m_view.size();
        while (b < e && matches(m_view[b]))
            ++b;
        while (e > b && matches(m_view[e - 1]))
            --e;
        return StringView(m_view.substr(b, e - b));
    }

    String toString() const { return m_isNull ? String() : String(m_view); }
    std::string toStdString() const { return std::string(m_view); }
    CString utf8() const { return m_isNull ? CString() : CString(std::string(m_view)); }

    friend bool operator==(StringView a, StringView b) { return a.m_view == b.m_view; }
    friend bool operator!=(StringView a, StringView b) { return a.m_view != b.m_view; }

private:
    static size_t toIndex(size_t position) { return position == std::string_view::npos ? notFound : position; }
    std::string_view m_view;
    bool m_isNull { true };
};

inline String::String(StringView view) : String(view.view(), view.isNull()) { }

inline bool equalIgnoringASCIICase(const String& a, const String& b) { return equalIgnoringASCIICase(a.view(), b.view()); }
inline bool equalLettersIgnoringASCIICase(StringView text, std::string_view lowercaseLetters) { return equalIgnoringASCIICase(text.view(), lowercaseLetters); }

// parseInteger: optional leading/trailing ASCII white space and one leading
// '+' (or '-' for signed types); everything else must be digits of `base`.
template<typename I>
inline std::optional<I> parseInteger(StringView text, int base = 10)
{
    static_assert(std::is_integral<I>::value, "integer type required");
    std::string_view s = trimASCIISpace(text.view());
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
        if (!s.empty() && (s.front() == '-' || s.front() == '+'))
            return std::nullopt;
    }
    if (s.empty() || (!std::is_signed<I>::value && s.front() == '-'))
        return std::nullopt;
    I value {};
    auto r = std::from_chars(s.data(), s.data() + s.size(), value, base);
    if (r.ec != std::errc() || r.ptr != s.data() + s.size())
        return std::nullopt;
    return value;
}

template<typename I>
inline std::optional<I> parseIntegerAllowingTrailingJunk(StringView text, int base = 10)
{
    std::string_view s = text.view();
    while (!s.empty() && isASCIISpace(s.front()))
        s.remove_prefix(1);
    size_t end = 0;
    if (end < s.size() && (s[end] == '+' || s[end] == '-'))
        ++end;
    while (end < s.size() && std::isxdigit(static_cast<unsigned char>(s[end])))
        ++end;
    while (end > 0) {
        if (auto v = parseInteger<I>(StringView(s.substr(0, end)), base))
            return v;
        --end;
    }
    return std::nullopt;
}

// ======================================================== AtomString ===
// Interned string: equal text => same object, so == is a pointer compare.
// One process-wide table guarded by a mutex (WTF keeps one table per
// thread, see wtf/text/AtomStringImpl.cpp:69). Entries are removed when the
// last AtomString referring to them goes away.

namespace detail {

struct AtomEntry {
    explicit AtomEntry(String s) : string(std::move(s)) { }
    String string;
};

class AtomTable {
public:
    static AtomTable& shared()
    {
        static AtomTable* table = new AtomTable; // never destroyed: atoms may outlive static destructors
        return *table;
    }

    std::shared_ptr<const AtomEntry> intern(std::string_view text)
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        auto it = m_entries.find(text);
        if (it != m_entries.end()) {
            if (auto existing = it->second.lock())
                return existing;
            m_entries.erase(it); // expired entry whose deleter has not run yet
        }
        auto* raw = new AtomEntry(String(text));
        std::shared_ptr<const AtomEntry> entry(raw, [](const AtomEntry* e) { AtomTable::shared().release(e); });
        m_entries.emplace(raw->string.view(), entry);
        return entry;
    }

    size_t size()
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_entries.size();
    }

private:
    void release(const AtomEntry* entry)
    {
        {
            std::lock_guard<std::mutex> guard(m_mutex);
            auto it = m_entries.find(entry->string.view());
            // A newer entry for the same text may have replaced ours; keep it.
            if (it != m_entries.end() && it->second.expired())
                m_entries.erase(it);
        }
        delete entry;
    }

    std::mutex m_mutex;
    std::unordered_map<std::string_view, std::weak_ptr<const AtomEntry>> m_entries;
};

} // namespace detail

class AtomString {
public:
    AtomString() = default; // null
    AtomString(const char* s) { if (s) m_entry = detail::AtomTable::shared().intern(s); }
    AtomString(std::string_view s) : m_entry(detail::AtomTable::shared().intern(s)) { }
    AtomString(const std::string& s) : AtomString(std::string_view(s)) { }
    AtomString(ASCIILiteral s) { if (!s.isNull()) m_entry = detail::AtomTable::shared().intern(s.view()); }
    AtomString(const String& s) { if (!s.isNull()) m_entry = detail::AtomTable::shared().intern(s.view()); }
    explicit AtomString(StringView s) { if (!s.isNull()) m_entry = detail::AtomTable::shared().intern(s.view()); }

    static AtomString fromUTF8(std::string_view s) { return unicode::isValidUTF8(s) ? AtomString(s) : AtomString(); }
    static AtomString fromUTF8(const char* s) { return s ? fromUTF8(std::string_view(s)) : AtomString(); }

    bool isNull() const { return !m_entry; }
    bool isEmpty() const { return string().isEmpty(); }
    size_t length() const { return string().length(); }
    const String& string() const { return m_entry ? m_entry->string : nullString(); }
    operator const String&() const { return string(); }
    std::string_view view() const { return string().view(); }
    CString utf8() const { return string().utf8(); }
    const void* impl() const { return m_entry.get(); }

    bool contains(std::string_view s) const { return string().contains(s); }
    bool startsWith(std::string_view s) const { return string().startsWith(s); }
    bool endsWith(std::string_view s) const { return string().endsWith(s); }
    AtomString convertToASCIILowercase() const { return isNull() ? AtomString() : AtomString(string().convertToASCIILowercase()); }
    AtomString convertToASCIIUppercase() const { return isNull() ? AtomString() : AtomString(string().convertToASCIIUppercase()); }

    // Identity comparison (same table entry), O(1).
    friend bool operator==(const AtomString& a, const AtomString& b) { return a.m_entry == b.m_entry; }
    friend bool operator!=(const AtomString& a, const AtomString& b) { return a.m_entry != b.m_entry; }
    // Content comparison with non-atom strings.
    friend bool operator==(const AtomString& a, const String& b) { return a.string() == b; }
    friend bool operator==(const String& a, const AtomString& b) { return a == b.string(); }
    friend bool operator!=(const AtomString& a, const String& b) { return !(a == b); }
    friend bool operator!=(const String& a, const AtomString& b) { return !(a == b); }
    friend bool operator==(const AtomString& a, const char* b) { return a.string() == b; }
    friend bool operator!=(const AtomString& a, const char* b) { return !(a == b); }

    // Number of live interned strings (diagnostics).
    static size_t tableSize() { return detail::AtomTable::shared().size(); }

private:
    static const String& nullString()
    {
        static const String null;
        return null;
    }
    std::shared_ptr<const detail::AtomEntry> m_entry;
};

inline StringView::StringView(const AtomString& s) : StringView(s.string()) { }

inline const AtomString& nullAtom()
{
    static const AtomString null;
    return null;
}
inline const AtomString& emptyAtom()
{
    static const AtomString* empty = new AtomString(std::string_view()); // kept alive for the process
    return *empty;
}

// ================================================ makeString/StringBuilder ===

namespace detail {

// One argument of makeString/StringBuilder::append, converted to text.
// Numbers are formatted into the local buffer (no heap allocation).
class StringPiece {
public:
    StringPiece(const String& s) : m_view(s.view()) { }
    StringPiece(const AtomString& s) : m_view(s.view()) { }
    StringPiece(StringView s) : m_view(s.view()) { }
    StringPiece(const CString& s) : m_view(s.view()) { }
    StringPiece(ASCIILiteral s) : m_view(s.view()) { }
    StringPiece(const std::string& s) : m_view(s) { }
    StringPiece(std::string_view s) : m_view(s) { }
    StringPiece(const char* s) : m_view(s ? std::string_view(s) : std::string_view()) { }
    StringPiece(char c) : m_view(m_bytes, 1) { m_bytes[0] = c; }
    template<typename N, typename = std::enable_if_t<std::is_arithmetic<N>::value && !std::is_same<N, char>::value && !std::is_same<N, bool>::value>>
    StringPiece(N number)
    {
        size_t n;
        if constexpr (std::is_floating_point<N>::value)
            n = formatShortest(number, m_bytes, sizeof(m_bytes));
        else
            n = formatInteger(number, m_bytes, sizeof(m_bytes));
        m_view = std::string_view(m_bytes, n);
    }
    StringPiece(bool) = delete;
    StringPiece(const StringPiece&) = delete;
    StringPiece& operator=(const StringPiece&) = delete;

    std::string_view view() const { return m_view; }

private:
    char m_bytes[40];
    std::string_view m_view;
};

template<typename... Args>
inline void appendPieces(std::string& out, const Args&... args)
{
    const StringPiece pieces[] = { StringPiece(args)... };
    size_t total = out.size();
    for (const auto& p : pieces)
        total += p.view().size();
    out.reserve(total);
    for (const auto& p : pieces)
        out.append(p.view());
}

} // namespace detail

// makeString("frame ", index, ": ", 29.97) -> "frame 3: 29.97" (one allocation).
template<typename... Args>
inline String makeString(const Args&... args)
{
    static_assert(sizeof...(Args) > 0, "makeString needs at least one argument");
    std::string out;
    detail::appendPieces(out, args...);
    return String(std::move(out));
}

class StringBuilder {
public:
    template<typename... Args> void append(const Args&... args)
    {
        static_assert(sizeof...(Args) > 0, "append needs at least one argument");
        detail::appendPieces(m_bytes, args...);
        m_hasAppended = true;
    }
    void appendCharacters(const char* s, size_t n)
    {
        m_bytes.append(s, n);
        m_hasAppended = true;
    }

    // An untouched builder yields a null String; otherwise the text so far.
    String toString() const { return m_hasAppended ? String(m_bytes) : String(); }
    String toStringPreserveCapacity() const { return toString(); }
    StringView view() const { return StringView(std::string_view(m_bytes)); }

    size_t length() const { return m_bytes.size(); }
    bool isEmpty() const { return m_bytes.empty(); }
    char operator[](size_t i) const
    {
        STD_COMPAT_RELEASE_ASSERT(i < m_bytes.size());
        return m_bytes[i];
    }
    void reserveCapacity(size_t n) { m_bytes.reserve(n); }
    void shrink(size_t newLength)
    {
        if (newLength < m_bytes.size())
            m_bytes.resize(newLength);
    }
    void clear()
    {
        m_bytes.clear();
        m_hasAppended = false;
    }

private:
    std::string m_bytes;
    bool m_hasAppended { false };
};

inline String operator+(const String& a, const String& b) { return makeString(a, b); }
inline String operator+(const String& a, const char* b) { return makeString(a, b); }
inline String operator+(const char* a, const String& b) { return makeString(a, b); }
inline String operator+(const String& a, char b) { return makeString(a, b); }
inline String operator+(char a, const String& b) { return makeString(a, b); }
inline String operator+(const String& a, ASCIILiteral b) { return makeString(a, b); }
inline String operator+(ASCIILiteral a, const String& b) { return makeString(a, b); }
inline String operator+(const String& a, StringView b) { return makeString(a, b); }

} // namespace std_compat

// ================================================== std::hash support ===

namespace std {
template<> struct hash<std_compat::String> {
    size_t operator()(const std_compat::String& s) const { return s.hash(); }
};
template<> struct hash<std_compat::AtomString> {
    size_t operator()(const std_compat::AtomString& s) const { return hash<const void*> {}(s.impl()); }
};
template<> struct hash<std_compat::StringView> {
    size_t operator()(std_compat::StringView s) const { return hash<string_view> {}(s.view()); }
};
template<> struct hash<std_compat::CString> {
    size_t operator()(const std_compat::CString& s) const { return hash<string_view> {}(s.view()); }
};
template<typename T> struct hash<std_compat::RefPtr<T>> {
    size_t operator()(const std_compat::RefPtr<T>& p) const { return hash<T*> {}(p.get()); }
};
template<typename T> struct hash<std_compat::Ref<T>> {
    size_t operator()(const std_compat::Ref<T>& p) const { return hash<T*> {}(p.ptr()); }
};
} // namespace std

// ==================================================== optional names ===

#if defined(STD_COMPAT_GLOBAL_NAMES)
using std_compat::adoptRef;
using std_compat::ASCIILiteral;
using std_compat::Atomic;
using std_compat::AtomString;
using std_compat::CanMakeWeakPtr;
using std_compat::Checked;
using std_compat::Condition;
using std_compat::CrashOnOverflow;
using std_compat::CString;
using std_compat::Deque;
using std_compat::emptyAtom;
using std_compat::emptyString;
using std_compat::equalIgnoringASCIICase;
using std_compat::Function;
using std_compat::HashMap;
using std_compat::HashSet;
using std_compat::ListHashSet;
using std_compat::Lock;
using std_compat::Locker;
using std_compat::makeString;
using std_compat::makeUniqueRef;
using std_compat::notFound;
using std_compat::nullAtom;
using std_compat::parseInteger;
using std_compat::RecordOverflow;
using std_compat::Ref;
using std_compat::RefCounted;
using std_compat::RefPtr;
using std_compat::String;
using std_compat::StringBuilder;
using std_compat::StringView;
using std_compat::ThreadSafeRefCounted;
using std_compat::UniqueRef;
using std_compat::Vector;
using std_compat::WeakPtr;
using std_compat::WeakPtrFactory;
using namespace std_compat::literals;
#endif

#if defined(STD_COMPAT_WTF_MACROS)
#ifndef ASSERT
#define ASSERT(...) STD_COMPAT_ASSERT(__VA_ARGS__)
#endif
#ifndef ASSERT_NOT_REACHED
#define ASSERT_NOT_REACHED(...) STD_COMPAT_ASSERT_NOT_REACHED()
#endif
#ifndef ASSERT_UNUSED
#define ASSERT_UNUSED(variable, ...) ((void)(variable), STD_COMPAT_ASSERT(__VA_ARGS__))
#endif
#ifndef ASSERT_WITH_MESSAGE
#define ASSERT_WITH_MESSAGE(...) STD_COMPAT_ASSERT(__VA_ARGS__)
#endif
#ifndef RELEASE_ASSERT
#define RELEASE_ASSERT(...) STD_COMPAT_RELEASE_ASSERT(__VA_ARGS__)
#endif
#ifndef RELEASE_ASSERT_NOT_REACHED
#define RELEASE_ASSERT_NOT_REACHED(...) STD_COMPAT_RELEASE_ASSERT_NOT_REACHED()
#endif
#ifndef CRASH
#define CRASH() STD_COMPAT_CRASH()
#endif
#ifndef UNUSED_PARAM
#define UNUSED_PARAM(variable) (void)(variable)
#endif
#ifndef WTFMove
#define WTFMove(value) std::move(value)
#endif
#ifndef WTF_MAKE_FAST_ALLOCATED
#define WTF_MAKE_FAST_ALLOCATED
#endif
#ifndef WTF_MAKE_STRUCT_FAST_ALLOCATED
#define WTF_MAKE_STRUCT_FAST_ALLOCATED
#endif
#ifndef WTF_MAKE_NONCOPYABLE
#define WTF_MAKE_NONCOPYABLE(Type) Type(const Type&) = delete; Type& operator=(const Type&) = delete
#endif
#endif
