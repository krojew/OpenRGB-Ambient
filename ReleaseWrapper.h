#ifndef OPENRGB_AMBIENT_RELEASEWRAPPER_H
#define OPENRGB_AMBIENT_RELEASEWRAPPER_H

#include <memory>

// An empty handle for a null pointer, so a failed creation call cannot produce a handle that
// tests as valid and releases a null interface on destruction.
template <typename T>
std::shared_ptr<T> releasing(T* z)
{
    if (z == nullptr)
        return {};

    return std::shared_ptr<T>(z, [](T *p) { p->Release(); });
}

#endif //OPENRGB_AMBIENT_RELEASEWRAPPER_H
