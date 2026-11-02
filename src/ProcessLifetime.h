#pragma once

namespace ws
{
// SKSE plugins live until process exit. Their engine/D3D resources must not be
// released by CRT static destructors under the loader lock: the engine and GPU
// driver can already have torn down their owners. Windows reclaims this storage
// at exit. Ordinary scene resets still release resources during gameplay.
template <class T> T& ProcessLifetime()
{
    static T* const instance = new T;
    return *instance;
}
} // namespace ws
