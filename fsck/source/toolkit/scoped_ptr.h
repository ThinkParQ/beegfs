#ifndef SCOPED_PTR_H
#define SCOPED_PTR_H

#include <memory>
#include <utility>

// Drop-in replacement for boost::scoped_ptr
template<typename T, typename Deleter = std::default_delete<T>>
class scoped_ptr
{
public:
    // Construction
    explicit scoped_ptr(T* ptr = nullptr) : ptr_(ptr) {}
    
    // Support custom deleters (like boost::scoped_ptr doesn't, but nice to have)
    explicit scoped_ptr(T* ptr, Deleter d) : ptr_(ptr, std::move(d)) {}

    // Delete copy
    scoped_ptr(const scoped_ptr&)            = delete;
    scoped_ptr& operator=(const scoped_ptr&) = delete;

    // Delete move  <-- the key enforcement
    // NOTE This is the notable difference between 
    // boost::scoped_ptr and std::unique_ptr.
    // This prevents use in containers and use as a return value, the scoped_ptr will stay in its scope.
    scoped_ptr(scoped_ptr&&)            = delete;
    scoped_ptr& operator=(scoped_ptr&&) = delete;

    // Delegate everything else to unique_ptr
    void reset(T* ptr = nullptr)  { ptr_.reset(ptr); }
    T*   release()                = delete; // match scoped_ptr semantics: no escape
    T*   get()              const { return ptr_.get(); }
    T&   operator*()        const { return *ptr_; }
    T*   operator->()       const { return ptr_.get(); }
    explicit operator bool()const { return static_cast<bool>(ptr_); }

    void swap(scoped_ptr& other) noexcept { ptr_.swap(other.ptr_); }

private:
    std::unique_ptr<T, Deleter> ptr_;
};


#endif /* SCOPED_PTR_H */
