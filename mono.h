// Acesso ao Mono do jogo: classes, campos e métodos por nome, com cache.
// Tudo aqui só pode ser usado na thread principal do Unity.
#pragma once
#include <windows.h>

#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

struct Obj;  // MonoObject
using Klass = void*;

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(V3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(V3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float k) const { return {x * k, y * k, z * k}; }
    float mag() const { return sqrtf(x * x + y * y + z * z); }
    V3 norm() const { float m = mag(); return m > 1e-5f ? *this * (1 / m) : V3{}; }
    float dot(V3 o) const { return x * o.x + y * o.y + z * o.z; }
};
struct Quat { float x = 0, y = 0, z = 0, w = 1; };
struct Mat4 {  // colunas, como no Unity
    float m[16];
    Mat4 operator*(const Mat4& b) const {
        Mat4 r{};
        for (int c = 0; c < 4; c++)
            for (int l = 0; l < 4; l++)
                for (int k = 0; k < 4; k++) r.m[c * 4 + l] += m[k * 4 + l] * b.m[c * 4 + k];
        return r;
    }
};

namespace mono {
#define MONO_API(X)                                                                  \
    X(void*, mono_get_root_domain, ())                                               \
    X(void*, mono_domain_get, ())                                                    \
    X(void, mono_assembly_foreach, (void (*)(void*, void*), void*))                  \
    X(void*, mono_assembly_get_image, (void*))                                       \
    X(const char*, mono_image_get_name, (void*))                                     \
    X(Klass, mono_class_from_name, (void*, const char*, const char*))                \
    X(void*, mono_class_get_field_from_name, (Klass, const char*))                   \
    X(void*, mono_class_get_method_from_name, (Klass, const char*, int))             \
    X(Klass, mono_class_get_parent, (Klass))                                         \
    X(Klass, mono_object_get_class, (Obj*))                                          \
    X(unsigned, mono_field_get_offset, (void*))                                      \
    X(void*, mono_class_vtable, (void*, Klass))                                      \
    X(void, mono_runtime_class_init, (void*))                                        \
    X(void, mono_field_static_get_value, (void*, void*, void*))                      \
    X(void, mono_field_static_set_value, (void*, void*, void*))                      \
    X(Obj*, mono_runtime_invoke, (void*, void*, void**, Obj**))                      \
    X(void*, mono_object_unbox, (Obj*))                                              \
    X(Obj*, mono_object_new, (void*, Klass))                                         \
    X(Obj*, mono_string_new, (void*, const char*))                                   \
    X(char*, mono_string_to_utf8, (Obj*))                                            \
    X(void, mono_free, (void*))                                                      \
    X(uintptr_t, mono_array_length, (Obj*))                                          \
    X(char*, mono_array_addr_with_size, (Obj*, int, uintptr_t))                      \
    X(void*, mono_class_get_type, (Klass))                                           \
    X(Obj*, mono_type_get_object, (void*, void*))                                    \
    X(void*, mono_compile_method, (void*))                                           \
    X(void, mono_field_set_value, (Obj*, void*, void*))                              \
    X(unsigned, mono_gchandle_new, (Obj*, int))                                      \
    X(void, mono_gchandle_free, (unsigned))
#define X(ret, nome, args) inline ret(*nome) args = nullptr;
MONO_API(X)
#undef X

inline bool iniciar() {
    HMODULE m = GetModuleHandleW(L"mono-2.0-bdwgc.dll");
    if (!m) return false;
    bool ok = true;
#define X(ret, nome, args) ok &= (nome = (ret(*) args)GetProcAddress(m, #nome)) != nullptr;
    MONO_API(X)
#undef X
    return ok;
}

inline std::vector<std::string> faltando;  // nomes não encontrados (outra versão do jogo)
inline void falta(const std::string& s) {
    if (faltando.size() < 60) faltando.push_back(s);
}

inline std::unordered_map<std::string, void*>& imagens() {
    static std::unordered_map<std::string, void*> m;
    return m;
}

// "Namespace.Classe"; procura no código do jogo e depois nos módulos do Unity.
inline Klass classe(const char* nome) {
    static std::unordered_map<std::string, Klass> cache;
    auto it = cache.find(nome);
    if (it != cache.end()) return it->second;
    if (imagens().empty())
        mono_assembly_foreach([](void* a, void*) {
            if (void* img = mono_assembly_get_image(a)) imagens()[mono_image_get_name(img)] = img;
        }, nullptr);
    std::string s = nome, ns;
    if (size_t p = s.rfind('.'); p != s.npos) { ns = s.substr(0, p); s = s.substr(p + 1); }
    Klass k = nullptr;
    if (void* jogo = imagens()["Assembly-CSharp"]) k = mono_class_from_name(jogo, ns.c_str(), s.c_str());
    for (auto& [n, img] : imagens())
        if (!k && img) k = mono_class_from_name(img, ns.c_str(), s.c_str());
    if (!k) falta(nome);
    return cache[nome] = k;
}

inline void* campo(Klass k, const char* nome) {
    static std::unordered_map<Klass, std::unordered_map<std::string, void*>> cache;
    auto& c = cache[k];
    auto it = c.find(nome);
    if (it != c.end()) return it->second;
    void* f = nullptr;
    std::string prop = std::string("<") + nome + ">k__BackingField";  // propriedade automática
    for (Klass x = k; x && !f; x = mono_class_get_parent(x)) {
        f = mono_class_get_field_from_name(x, nome);
        if (!f) f = mono_class_get_field_from_name(x, prop.c_str());
    }
    if (!f) falta(std::string("campo ") + nome);
    return c[nome] = f;
}

inline void* metodo(Klass k, const char* nome, int n) {
    static std::unordered_map<Klass, std::unordered_map<std::string, void*>> cache;
    if (!k) return nullptr;
    auto& c = cache[k];
    std::string chave = std::string(nome) + "/" + std::to_string(n);
    auto it = c.find(chave);
    if (it != c.end()) return it->second;
    void* m = nullptr;
    for (Klass x = k; x && !m; x = mono_class_get_parent(x)) m = mono_class_get_method_from_name(x, nome, n);
    if (!m) falta("método " + chave);
    return c[chave] = m;
}

// Objeto do Unity destruído continua existindo no C#, mas com m_CachedPtr zerado.
inline bool vivo(Obj* o) {
    if (!o) return false;
    static unsigned off = mono_field_get_offset(campo(classe("UnityEngine.Object"), "m_CachedPtr"));
    return *(void**)((char*)o + off) != nullptr;
}

// Ponteiro para um campo de instância (nulo se não existir).
template <class T> T* ref(Obj* o, const char* nome) {
    void* f = o ? campo(mono_object_get_class(o), nome) : nullptr;
    return f ? (T*)((char*)o + mono_field_get_offset(f)) : nullptr;
}
template <class T> T ler(Obj* o, const char* nome, T padrao = {}) {
    T* p = ref<T>(o, nome);
    return p ? *p : padrao;
}
template <class T> void por(Obj* o, const char* nome, T v) {
    if (T* p = ref<T>(o, nome)) *p = v;
}

template <class T> T ler_s(const char* cls, const char* nome, T padrao = {}) {
    Klass k = classe(cls);
    void* f = k ? campo(k, nome) : nullptr;
    if (!f) return padrao;
    void* vt = mono_class_vtable(mono_domain_get(), k);
    mono_runtime_class_init(vt);
    T v{};
    mono_field_static_get_value(vt, f, &v);
    return v;
}
template <class T> void por_s(const char* cls, const char* nome, T v) {
    static_assert(!std::is_pointer_v<T>, "use por_s_obj");
    Klass k = classe(cls);
    if (void* f = k ? campo(k, nome) : nullptr) mono_field_static_set_value(mono_class_vtable(mono_domain_get(), k), f, &v);
}

// Referências passam pela função do Mono, que avisa o GC incremental.
inline void por_obj(Obj* o, const char* nome, Obj* v) {
    if (void* f = o ? campo(mono_object_get_class(o), nome) : nullptr) mono_field_set_value(o, f, v);
}
inline void por_s_obj(const char* cls, const char* nome, Obj* v) {
    Klass k = classe(cls);
    if (void* f = k ? campo(k, nome) : nullptr) mono_field_static_set_value(mono_class_vtable(mono_domain_get(), k), f, v);
}

// Argumentos: ponteiro para valor, ou o próprio Obj* para referências.
inline Obj* chamar(void* m, Obj* eu, std::initializer_list<void*> args = {}) {
    if (!m) return nullptr;
    std::vector<void*> a(args);
    Obj* ex = nullptr;
    Obj* r = mono_runtime_invoke(m, eu, a.data(), &ex);
    return ex ? nullptr : r;
}
inline Obj* chamar(Obj* eu, const char* nome, std::initializer_list<void*> a = {}) {
    return eu ? chamar(metodo(mono_object_get_class(eu), nome, (int)a.size()), eu, a) : nullptr;
}
inline Obj* chamar_s(const char* cls, const char* nome, std::initializer_list<void*> a = {}) {
    return chamar(metodo(classe(cls), nome, (int)a.size()), nullptr, a);
}
template <class T> T valor(Obj* caixa, T padrao = {}) { return caixa ? *(T*)mono_object_unbox(caixa) : padrao; }

inline std::string texto(Obj* s) {
    if (!s) return "";
    char* c = mono_string_to_utf8(s);
    std::string r = c ? c : "";
    mono_free(c);
    return r;
}
inline Obj* str(const char* s) { return mono_string_new(mono_domain_get(), s); }

inline std::vector<Obj*> array(Obj* a, size_t n = SIZE_MAX) {
    std::vector<Obj*> r;
    if (!a) return r;
    n = (std::min)(n, (size_t)mono_array_length(a));
    for (size_t i = 0; i < n; i++)
        if (Obj* o = *(Obj**)mono_array_addr_with_size(a, 8, i)) r.push_back(o);
    return r;
}
inline std::vector<Obj*> lista(Obj* l) {
    return l ? array(ler<Obj*>(l, "_items"), (size_t)(std::max)(0, ler<int>(l, "_size"))) : std::vector<Obj*>{};
}

inline Obj* transform(Obj* comp) { return vivo(comp) ? chamar(comp, "get_transform") : nullptr; }
inline V3 pos_t(Obj* t) { return vivo(t) ? valor<V3>(chamar(t, "get_position")) : V3{}; }
inline V3 pos(Obj* comp) { return pos_t(transform(comp)); }
inline Obj* componente(Obj* comp, const char* cls) {
    Klass k = classe(cls);
    if (!k || !vivo(comp)) return nullptr;
    // GetComponent(Type) e GetComponent(string) têm 1 argumento: usa GetComponentInChildren(Type, bool).
    bool inativos = true;
    Obj* r = chamar(comp, "GetComponentInChildren", {mono_type_get_object(mono_domain_get(), mono_class_get_type(k)), &inativos});
    return vivo(r) ? r : nullptr;
}
}  // namespace mono
