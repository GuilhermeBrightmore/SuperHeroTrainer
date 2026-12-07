// Trainer do Super Hero Royale (partida local contra bots). INSERT abre o menu, END descarrega.
// Thread principal do Unity: lê e altera o jogo (tick). Thread de render: só desenha a cópia dos dados.
#define NOMINMAX
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <sstream>

#include "mono.h"

#include <d3d11.h>
#include <dxgi1_2.h>

#include "externo/imgui/imgui.h"
#include "externo/imgui/imgui_impl_dx11.h"
#include "externo/imgui/imgui_impl_win32.h"
#include "externo/minhook/include/MinHook.h"
#include "externo/minhook/src/hde/hde64.h"

IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
using namespace mono;

constexpr UINT WM_TICK = WM_APP + 0x5A1;
constexpr float RAD = 57.29578f;

// ------------------------------------------------------------ opções (escritas pelo menu)

struct Opcoes {
    // jogador
    bool vida = false, voar = false, jet = false, jet_teto = false, sem_atordoar = false, gel = false, itens = false;
    float voar_vel = 25, vel = 1, pulo = 1, tamanho = 1;
    // armas
    bool municao = false, recarga = false, sem_espalhar = false, sem_recuo = false, auto_todas = false, um_tiro = false;
    float cadencia = 1, dano = 1;
    // mira
    bool aim = false, aim_silencioso = false, aim_visivel = true, gatilho = false, ver_fov = true;
    int aim_parte = 0, aim_tecla = 0;  // 0 cabeça, 1 peito | 0 botão direito, 1 botão esquerdo, 2 sempre
    float aim_fov = 8, aim_suave = 4, aim_dist = 250;
    // esp
    bool esp = false, caixa = true, barra = true, nome = true, arma = true, linha = false, ponto_cabeca = true;
    bool loot = false, carros = false, cruz = false;
    int loot_min = 2;
    float esp_dist = 400, loot_dist = 120;
    // bots
    bool congelar = false, cegos = false;
    float bot_tam = 1, bot_cabeca = 1;
    // veículo
    bool nitro = false, carro_vida = false, carro_voa = false;
    float carro_vel = 40;
    // mundo
    bool zona = false;
    float tempo = 1, fov = 60;
    bool usar_fov = false;
} op;

enum { T_NORMAL, T_EXPLOSIVO, T_TELEPORTE, T_GEL, T_FUMACA, T_GRANADA, T_CARRO, T_TROCAR, T_CEU, T_ENCOLHER, T_AGIGANTAR, T_PUXAR };
struct Troll {
    int tiro = 0, forma = 0, minha_forma = 0, formacao = 0;
    float maos = 1, pes = 1, minha_cabeca = 1, gravidade = 1, gravidade_mundo = 1, tom = 1, caos_s = 8;
    bool espelho = false, abate_explode = false, lento_no_abate = false, chuva_granadas = false, balada = false;
    bool bebado = false, beyblade = false, tremor = false, caos = false;
} tr;

std::atomic<bool> menu_aberto{false}, saindo{false}, limpo{false}, bloqueado{true};
HWND janela;
HMODULE eu_dll;

// ------------------------------------------------------------ dados copiados para o desenho

struct AlvoDesenho { V3 pe, cabeca; std::string nome, arma; float vida, dist; bool visivel; };
struct MarcaDesenho { V3 p; std::string txt; unsigned cor; };
struct Quadro {
    Mat4 vp{};
    bool camera = false, partida = false;
    float fov = 60;
    std::vector<AlvoDesenho> alvos;
    std::vector<MarcaDesenho> marcas;
};
std::mutex trava;       // quadro, listas, ações e mensagem
// Eventos de entrada (principal) x desenho (render). Recursiva: SetCapture/ReleaseCapture do ImGui chamam a janela de novo.
std::recursive_mutex trava_imgui;
Quadro quadro;
struct Item { std::string id, nome; };
std::vector<Item> armas_lista, herois_lista;
std::vector<std::function<void()>> acoes;
std::string mensagem, resumo = "Aguardando o jogo...";

void agendar(std::function<void()> f) { std::lock_guard g(trava); acoes.push_back(std::move(f)); }
void avisar(std::string s) { std::lock_guard g(trava); mensagem = std::move(s); }

// ------------------------------------------------------------ estado da thread principal

Obj *jogador, *eu, *pc, *arma_obj, *rig, *inv;  // JogadorBR e seus componentes; refeitos a cada tick
Obj* alvo_mira;
V3 alvo_pos;
bool apertar_gatilho = false;
std::vector<std::function<void()>> depois;  // efeitos pedidos dentro dos ganchos, feitos no próximo tick
std::function<void()> ultima;               // última trollagem clicada (F11 repete)
bool dano_do_trainer = false;
ULONGLONG lento_ate = 0;
void efeito_no_mundo(V3 p);
void efeito_no_bot(Obj* c);
void explodir(V3 p, float raio);
void matar(Obj* c);
float agora = 0, dt = 0;

bool em_foco() { return GetForegroundWindow() == janela && !menu_aberto; }
bool tecla(int k) { return (GetAsyncKeyState(k) & 0x8000) && em_foco(); }

// Guarda o valor original de um campo float e aplica um fator; com fator 1, devolve o original.
std::map<float*, float> originais;
void escalar(Obj* o, const char* campo, float fator) {
    float* p = ref<float>(o, campo);
    if (!p) return;
    auto it = originais.find(p);
    if (fator == 1) {
        if (it != originais.end()) { *p = it->second; originais.erase(it); }
        return;
    }
    if (it == originais.end()) it = originais.emplace(p, *p).first;
    *p = it->second * fator;
}

void escala_t(Obj* t, float s) {
    V3 v{s, s, s};
    if (vivo(t)) chamar(t, "set_localScale", {&v});
}

bool linha_livre(V3 a, V3 b) {
    int mascara = 1025;  // cenário: a mesma máscara de colisão da câmera
    return !valor<bool>(chamar_s("UnityEngine.Physics", "Linecast", {&a, &b, &mascara}));
}

std::vector<Obj*> combatentes(bool so_vivos = true) {
    std::vector<Obj*> r;
    for (Obj* c : lista(ler_s<Obj*>("Combatant", "All")))
        if (c != eu && vivo(c) && (!so_vivos || ler<float>(c, "Hp") > 0)) r.push_back(c);
    return r;
}

// ------------------------------------------------------------ ganchos nos métodos do jogo

using FnDano = bool (*)(Obj*, char*);
using FnEspalhar = float (*)(Obj*, Obj*);
using FnRecuo = void (*)(Obj*, float, float);
using FnChute = void (*)(Obj*, float);
using FnVel = void (*)(Obj*, float*);
using FnTraco = V3* (*)(Obj*, V3*, V3*, Obj*, long long);
using FnFogo = bool (*)();
FnDano dano_orig;
FnEspalhar espalhar_orig;
FnRecuo recuo_orig;
FnChute chute_orig;
FnVel vel_orig;
FnTraco traco_orig;
FnFogo fogo_orig;
unsigned off_atacante, off_valor;

bool dano_novo(Obj* alvo, char* info) {
    if (bloqueado || !eu || dano_do_trainer) return dano_orig(alvo, info);
    Obj* autor = *(Obj**)(info + off_atacante);
    if (alvo == eu) {
        if (tr.espelho && autor && autor != eu && depois.size() < 20) depois.push_back([autor] { if (vivo(autor)) explodir(pos(autor), 2); });
        return op.vida ? false : dano_orig(alvo, info);
    }
    if (autor != eu) return dano_orig(alvo, info);
    if (tr.tiro >= T_TROCAR) {  // estes tiros fazem graça em vez de ferir; um efeito por alvo a cada tick (escopeta)
        static Obj* ultimo = nullptr;
        if (depois.empty()) ultimo = nullptr;
        if (alvo != ultimo && depois.size() < 20) depois.push_back([alvo] { efeito_no_bot(alvo); });
        ultimo = alvo;
        return false;
    }
    float* hp = ref<float>(alvo, "Hp");
    // Tira a vida extra antes do golpe, porque o jogo limita o dano por disparo.
    if (hp && *hp > 0) {
        float extra = op.um_tiro ? 1e9f : *(float*)(info + off_valor) * (op.dano - 1);
        if (extra > 0) *hp = std::max(0.01f, *hp - extra);
    }
    bool estava = hp && *hp > 0, r = dano_orig(alvo, info);
    if (tr.abate_explode && estava && *hp <= 0 && depois.size() < 20) depois.push_back([p = pos(alvo)] { explodir(p, 5); });
    return r;
}
float espalhar_novo(Obj* g, Obj* w) { return !bloqueado && op.sem_espalhar ? 0.f : espalhar_orig(g, w); }
void recuo_novo(Obj* c, float a, float b) { if (bloqueado || !op.sem_recuo) recuo_orig(c, a, b); }
void chute_novo(Obj* c, float d) {
    chute_orig(c, d);
    if (!bloqueado && op.sem_recuo) por<float>(c, "chuteV2", 0);
}
void vel_nova(Obj* p, float* v) {
    vel_orig(p, v);
    if (!bloqueado && p == pc) *v *= op.vel;
}
V3* traco_novo(Obj* g, V3* ret, V3* dir, Obj* w, long long id) {
    if (!bloqueado && op.aim_silencioso && g == arma_obj && vivo(alvo_mira))
        if (Obj* cam = ler<Obj*>(g, "cam"); vivo(cam)) *dir = (alvo_pos - pos(cam)).norm();
    V3* r = traco_orig(g, ret, dir, w, id);
    if (!bloqueado && g == arma_obj && tr.tiro && tr.tiro < T_TROCAR && depois.size() < 4) depois.push_back([p = *ret] { efeito_no_mundo(p); });
    return r;
}
bool fogo_novo() { return fogo_orig() || (!bloqueado && apertar_gatilho && !menu_aberto); }

// O código do Mono fica longe de memória livre, então o MinHook (salto de 32 bits) nem sempre serve aqui.
// Salto absoluto de 14 bytes; instalado e removido só na thread principal, a única que roda estes métodos.
struct Remendo { unsigned char* p; unsigned char antes[14]; };
std::vector<Remendo> remendos;

void salto(unsigned char* de, void* para) {
    const unsigned char jmp[6] = {0xFF, 0x25, 0, 0, 0, 0};  // jmp [rip+0]
    memcpy(de, jmp, 6);
    memcpy(de + 6, &para, 8);
}
void escrever(unsigned char* p, const std::function<void()>& f) {
    DWORD prot;
    VirtualProtect(p, 14, PAGE_EXECUTE_READWRITE, &prot);
    f();
    VirtualProtect(p, 14, prot, &prot);
    FlushInstructionCache(GetCurrentProcess(), p, 14);
}

template <class F> void gancho(const char* cls, const char* nome, int n, F novo, F& orig) {
    void* m = metodo(classe(cls), nome, n);
    auto* p = m ? (unsigned char*)mono_compile_method(m) : nullptr;
    size_t tam = 0;
    while (p && tam < 14) {
        hde64s h;
        unsigned k = hde64_disasm(p + tam, &h);
        bool rip = (h.flags & F_MODRM) && h.modrm_mod == 0 && h.modrm_rm == 5;
        if ((h.flags & (F_ERROR | F_RELATIVE)) || rip || h.opcode == 0xC3) p = nullptr;  // não dá para mover
        tam += k;
    }
    auto* ponte = p ? (unsigned char*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE) : nullptr;
    if (!ponte) return falta(std::string("gancho ") + cls + "." + nome);
    memcpy(ponte, p, tam);
    salto(ponte + tam, p + tam);
    orig = (F)ponte;
    Remendo r{p};
    memcpy(r.antes, p, 14);
    remendos.push_back(r);
    escrever(p, [&] { salto(p, (void*)novo); });
}
void soltar_ganchos() {
    for (auto& r : remendos) escrever(r.p, [&] { memcpy(r.p, r.antes, 14); });
    remendos.clear();
}

void preparar() {
    Klass d = classe("DamageInfo");
    void *fa = d ? campo(d, "attacker") : nullptr, *fv = d ? campo(d, "amount") : nullptr;
    if (fa && fv) {
        off_atacante = mono_field_get_offset(fa) - 16;  // struct sem o cabeçalho de objeto
        off_valor = mono_field_get_offset(fv) - 16;
        gancho("Combatant", "ApplyDamage", 1, dano_novo, dano_orig);
    }
    gancho("SimpleGun", "ComputeSpread", 1, espalhar_novo, espalhar_orig);
    gancho("SimpleGun", "Trace", 3, traco_novo, traco_orig);
    gancho("ThirdPersonCamera", "AddRecoil", 2, recuo_novo, recuo_orig);
    gancho("ThirdPersonCamera", "AtualizarChuteV2", 1, chute_novo, chute_orig);
    gancho("PlayerController", "AR_VelocidadeAPe", 1, vel_nova, vel_orig);
    gancho("GameInput", "get_Fire", 0, fogo_novo, fogo_orig);

    std::vector<Item> h;
    for (Obj* i : array(ler_s<Obj*>("CatalogoPersonagens", "Todos")))
        h.push_back({texto(ler<Obj*>(i, "id")), texto(ler<Obj*>(i, "nome"))});
    std::lock_guard g(trava);
    herois_lista = h;
}

// ------------------------------------------------------------ armas

Obj* achar_arma(const std::string& id) {
    for (Obj* w : array(ler_s<Obj*>("WeaponData", "All")))
        if (texto(ler<Obj*>(w, "id")) == id) return w;
    return chamar_s("ArmasNovas", "Achar", {str(id.c_str())});
}

void listar_armas() {
    std::vector<Item> l;
    for (Obj* w : array(ler_s<Obj*>("WeaponData", "All")))
        l.push_back({texto(ler<Obj*>(w, "id")), texto(ler<Obj*>(w, "displayName"))});
    chamar_s("ArmasNovas", "Achar", {str("-")});  // força o jogo a carregar a tabela
    for (Obj* d : array(ler_s<Obj*>("ArmasNovas", "defs"))) {
        std::string id = texto(ler<Obj*>(d, "id"));
        if (achar_arma(id)) l.push_back({id, texto(ler<Obj*>(d, "nome")) + " (especial)"});
    }
    std::lock_guard g(trava);
    armas_lista = l;
}

void dar_arma(const std::string& id) {
    Obj* w = achar_arma(id);
    if (!w || !vivo(inv)) return avisar("Entre em uma partida primeiro.");
    int pente = ler<int>(w, "magazine"), reserva = 200, a = 0, b = 0;
    chamar(inv, "Give", {w, &pente, &reserva, &a, &b});
    avisar("Arma entregue: " + id);
}

void chuva_de_armas() {
    if (!vivo(eu)) return;
    V3 c = pos(eu);
    auto l = array(ler_s<Obj*>("WeaponData", "All"));
    for (size_t i = 0; i < l.size(); i++) {
        float ang = 6.2832f * i / l.size();
        V3 p = c + V3{cosf(ang) * 3, 0.5f, sinf(ang) * 3};
        int pente = ler<int>(l[i], "magazine"), reserva = 60;
        chamar_s("WeaponPickup", "Spawn", {l[i], &pente, &reserva, &p});
    }
}

// ------------------------------------------------------------ ações de um clique

void ir_para(V3 p) {
    float yaw = vivo(rig) ? ler<float>(rig, "yaw") : 0;
    if (vivo(pc)) chamar(pc, "Reposicionar", {&p, &yaw});
}

void mover_bot(Obj* c, V3 p) {
    Obj* ag = componente(c, "UnityEngine.AI.NavMeshAgent");
    if (ag && valor<bool>(chamar(ag, "get_enabled")) && valor<bool>(chamar(ag, "Warp", {&p}))) return;
    if (Obj* t = transform(c)) chamar(t, "set_position", {&p});
}

void matar(Obj* c) {
    Klass k = classe("DamageInfo");
    Obj* caixa = k ? mono_object_new(mono_domain_get(), k) : nullptr;
    if (!caixa) return;
    por<float>(caixa, "amount", 1e6f);
    por_obj(caixa, "attacker", eu);
    por_obj(caixa, "weaponName", str("Trainer"));
    por<float>(c, "Hp", 0.01f);
    dano_do_trainer = true;
    chamar(c, "ApplyDamage", {mono_object_unbox(caixa)});
    dano_do_trainer = false;
}

V3 frente() {
    float y = vivo(rig) ? ler<float>(rig, "yaw") / RAD : 0;
    return {sinf(y), 0, cosf(y)};
}

void matar_todos() {
    int n = 0;
    for (Obj* c : combatentes()) { matar(c); n++; }
    avisar("Eliminados: " + std::to_string(n));
}
void trazer_todos() {
    if (!vivo(eu)) return;
    V3 f = frente(), lado{f.z, 0, -f.x}, base = pos(eu) + f * 8;
    int i = 0;
    for (Obj* c : combatentes()) { mover_bot(c, base + lado * ((i % 8 - 3.5f) * 1.6f) + f * (float)(i / 8) * 2); i++; }
}
struct Voador { Obj* c; Obj* agente; V3 chao; float alt, vy, base; bool fogos; };
std::vector<Voador> voadores;  // bots lançados para o alto
void lancar(Obj* c, bool fogos) {
    if (std::ranges::any_of(voadores, [&](auto& v) { return v.c == c; })) return;
    Obj* ag = componente(c, "UnityEngine.AI.NavMeshAgent");
    if (ag && !valor<bool>(chamar(ag, "get_enabled"))) ag = nullptr;
    voadores.push_back({c, ag, pos(c), 0, 22.f + voadores.size() % 5 * 4, ag ? valor<float>(chamar(ag, "get_baseOffset")) : 0, fogos});
}
void lancar_todos() { for (Obj* c : combatentes()) lancar(c, false); }
void ir_ao_mais_perto() {
    Obj* m = nullptr;
    float d = 1e9f;
    V3 p = pos(eu);
    for (Obj* c : combatentes())
        if (float x = (pos(c) - p).mag(); x < d) { d = x; m = c; }
    if (m) ir_para(pos(m) - frente() * 3 + V3{0, 0.5f, 0});
}
void puxar_loot() {
    if (!vivo(eu)) return;
    V3 c = pos(eu);
    int n = 0;
    for (Obj* l : lista(ler_s<Obj*>("WeaponPickup", "All"))) {
        if (n >= 40) break;
        if (!vivo(l) || ler<bool>(l, "Taken") || valor<int>(chamar(l, "get_Rarity")) < op.loot_min) continue;
        float ang = n * 0.5f, r = 1.8f + n * 0.06f;
        V3 p = c + V3{cosf(ang) * r, 0.3f, sinf(ang) * r};
        chamar(transform(l), "set_position", {&p});
        n++;
    }
    avisar("Itens puxados: " + std::to_string(n));
}
void trazer_carro() {
    Obj* m = nullptr;
    float d = 1e9f;
    for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos")))
        if (vivo(v) && !ler<bool>(v, "Destruido"))
            if (float x = (pos(v) - pos(eu)).mag(); x < d) { d = x; m = v; }
    if (!m) return avisar("Nenhum veículo no mapa.");
    V3 p = pos(eu) + frente() * 5 + V3{0, 1.2f, 0}, zero{};
    if (Obj* rb = ler<Obj*>(m, "rb"); vivo(rb)) {
        chamar(rb, "set_position", {&p});
        chamar(rb, "set_linearVelocity", {&zero});
    }
    chamar(transform(m), "set_position", {&p});
}
void explodir_carros() {
    int n = 0;
    for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos")))
        if (vivo(v) && !ler<bool>(v, "Destruido") && !vivo(ler<Obj*>(v, "Motorista"))) { chamar(v, "Explodir"); n++; }
    avisar("Veículos explodidos: " + std::to_string(n));
}
// Os heróis fora do elenco atual usam um shader que não vai no jogo (ficam magenta): usa o conversor do próprio jogo.
void consertar_materiais(Obj* raiz) {
    Klass k = classe("UnityEngine.Renderer");
    if (!k || !vivo(raiz)) return;
    bool inativos = true;
    Obj* tipo = mono_type_get_object(mono_domain_get(), mono_class_get_type(k));
    for (Obj* r : array(chamar(chamar(raiz, "get_gameObject"), "GetComponentsInChildren", {tipo, &inativos}))) {
        bool mudou = false;
        for (Obj* m : array(chamar(r, "get_sharedMaterials"))) {
            Obj* sh = vivo(m) ? chamar(m, "get_shader") : nullptr;
            if (!vivo(m)) continue;
            std::string nome = vivo(sh) ? texto(chamar(sh, "get_name")) : "";
            if (nome.empty() || nome == "Prototype/PersonagemToon" || nome == "Hidden/InternalErrorShader" || !valor<bool>(chamar(sh, "get_isSupported")))
                mudou |= valor<bool>(chamar_s("ToonHDRP", "Converter", {m}));
        }
        if (mudou) chamar_s("ToonHDRP", "AjustarRenderer", {r});
    }
}
void virar_heroi(const std::string& id) {
    Obj* s = componente(jogador, "SkinDoJogador");
    if (!s) return avisar("Entre em uma partida primeiro.");
    bool ok = valor<bool>(chamar(s, "Trocar", {str(id.c_str())}));
    if (ok) consertar_materiais(ler<Obj*>(ler<Obj*>(s, "hero"), "animator"));
    avisar(ok ? "Agora você é " + id : id + " não tem modelo nesta versão.");
}
void proteger() {
    if (!vivo(eu)) return;
    int n = 4;
    float dur = 1e6f;
    chamar(eu, "EquipVest", {&n, &dur});
    chamar(eu, "EquipHelmet", {&n, &dur});
    float cura = 1e6f;
    chamar(eu, "Heal", {&cura});
}
void dar_ouro() {
    Obj* d = chamar_s("PerfilJogador", "get_Dados");
    if (!d) return;
    por<int>(d, "ouro", ler<int>(d, "ouro") + 10000);
    chamar_s("PerfilJogador", "Salvar");
    avisar("+10.000 de ouro gravado no perfil.");
}

// ------------------------------------------------------------ rotinas contínuas

bool voando = false;
V3 voo_pos;
void ligar_corpo(bool ligado) {
    if (!vivo(pc)) return;
    chamar(pc, "set_enabled", {&ligado});
    if (Obj* cc = ler<Obj*>(pc, "cc"); vivo(cc)) chamar(cc, "set_enabled", {&ligado});
}
void voar() {
    bool quer = op.voar && vivo(pc) && ler<float>(eu, "Hp") > 0 && !ler_s<bool>("ContextoJogador", "Dirigindo");
    if (quer && !voando) { voo_pos = pos(eu); ligar_corpo(false); voando = true; }
    if (!quer && voando) { voando = false; ligar_corpo(true); ir_para(pos(eu)); }
    if (!voando) return;
    float y = ler<float>(rig, "yaw") / RAD, p = ler<float>(rig, "pitch") / RAD;
    V3 f{sinf(y) * cosf(p), -sinf(p), cosf(y) * cosf(p)}, lado{cosf(y), 0, -sinf(y)}, m;
    if (tecla('W')) m = m + f;
    if (tecla('S')) m = m - f;
    if (tecla('D')) m = m + lado;
    if (tecla('A')) m = m - lado;
    if (tecla(VK_SPACE)) m.y += 1;
    if (tecla(VK_CONTROL)) m.y -= 1;
    voo_pos = voo_pos + m.norm() * (op.voar_vel * (tecla(VK_SHIFT) ? 3.f : 1.f) * dt);
    ligar_corpo(false);
    chamar(transform(eu), "set_position", {&voo_pos});
}

void cuidar_jogador() {
    if (op.vida) por<float>(eu, "Hp", ler<float>(eu, "maxHp"));
    if (op.sem_atordoar) por<float>(pc, "AtordoadoAte", -10);
    escalar(pc, "jumpHeight", op.pulo);
    if (Obj* j = ler_s<Obj*>("Jetpack", "Local"); vivo(j) && op.jet)
        if (Obj* c = ler<Obj*>(j, "Conta")) {
            por<float>(c, "Combustivel", 100);
            por<float>(c, "TravadoAte", -1);
            por<float>(c, "ImpulsoLivreEm", -1);
        }
    static bool teto = false;
    if (op.jet_teto != teto) por_s<bool>("JetpackConfig", "QaSemTeto", teto = op.jet_teto);
    if (op.gel)
        if (Obj* g = ler<Obj*>(jogador, "gloo"); vivo(g)) por<int>(g, "charges", std::max(1, ler<int>(g, "maxCharges")));
    if (op.itens) { por<int>(inv, "medkits", 3); por<int>(inv, "grenades", 3); }
    static float tam = 1;
    if (op.tamanho != tam) escala_t(transform(eu), tam = op.tamanho);
}

void cuidar_arma() {
    Obj* w = chamar(inv, "get_Current");
    if (!w || !vivo(arma_obj)) return;
    if (op.municao)
        if (Obj* a = ler<Obj*>(inv, "mag")) {
            int i = ler<int>(inv, "CurrentIndex");
            if (i >= 0 && i < (int)mono_array_length(a)) *(int*)mono_array_addr_with_size(a, 4, i) = ler<int>(w, "magazine");
        }
    if (op.recarga && ler<bool>(arma_obj, "Reloading")) { por<float>(arma_obj, "reloadEnd", 0); por<float>(arma_obj, "nextShell", 0); }
    if (op.cadencia > 1) {
        float limite = ler<float>(arma_obj, "lastShotTime") + ler<float>(w, "fireInterval") / op.cadencia;
        if (float* p = ref<float>(arma_obj, "nextShot")) *p = std::min(*p, limite);
    }
    if (op.auto_todas && tecla(VK_LBUTTON)) por<float>(arma_obj, "clickTime", agora);
}

void mirar(Obj* cam, float fov_tela) {
    alvo_mira = nullptr;
    apertar_gatilho = false;
    if (!(op.aim || op.aim_silencioso || op.gatilho) || !vivo(cam)) return;
    Obj* t = transform(cam);
    V3 o = pos_t(t), f = valor<V3>(chamar(t, "get_forward"));
    float melhor = std::min(op.aim_fov, fov_tela);
    for (Obj* c : combatentes()) {
        V3 p = valor<V3>(chamar(c, op.aim_parte ? "get_AimPosition" : "get_HeadPosition")), d = p - o;
        float dist = d.mag(), ang = acosf(std::clamp(d.norm().dot(f), -1.f, 1.f)) * RAD;
        if (dist > op.aim_dist || ang >= melhor || (op.aim_visivel && !linha_livre(o, p))) continue;
        melhor = ang;
        alvo_mira = c;
        alvo_pos = p;
    }
    if (!alvo_mira) return;
    float dist = (alvo_pos - o).mag();
    apertar_gatilho = op.gatilho && (op.aim_silencioso || melhor < atanf(0.18f / std::max(1.f, dist)) * RAD);
    bool ativo = op.aim_tecla == 2 ? em_foco() : tecla(op.aim_tecla ? VK_LBUTTON : VK_RBUTTON);
    if (!op.aim || !ativo) return;
    // Gira pela diferença entre a direção da câmera e a do alvo (a câmera fica atrás do ombro).
    auto yaw = [](V3 v) { return atan2f(v.x, v.z) * RAD; };
    auto pitch = [](V3 v) { return -asinf(std::clamp(v.norm().y, -1.f, 1.f)) * RAD; };
    V3 d = alvo_pos - o;
    float k = std::min(1.f, 1.f / std::max(1.f, op.aim_suave));
    float dy = remainderf(yaw(d) - yaw(f), 360.f), dp = pitch(d) - pitch(f);
    if (float* y = ref<float>(rig, "yaw")) *y += dy * k;
    if (float* p = ref<float>(rig, "pitch")) *p = std::clamp(*p + dp * k, -85.f, 75.f);
}

void cuidar_bots() {
    static bool parado = false;
    static std::vector<Obj*> desligados;  // só religa as IAs que este trainer desligou
    if (op.congelar != parado) {
        por_s<bool>("BotBrain", "TesteParado", parado = op.congelar);
        bool sim = true;
        if (!parado)
            for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All")))
                if (vivo(b) && std::ranges::count(desligados, b)) chamar(b, "set_enabled", {&sim});
        desligados.clear();
    }
    static float prox = 0, tam = 1, cab = 1;
    static bool cegos = false;
    if (agora < prox && agora > prox - 1 && !saindo) return;
    prox = agora + 0.5f;
    if (parado)
        for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All"))) {
            Obj* c = vivo(b) ? ler<Obj*>(b, "combatant") : nullptr;
            if (!vivo(c) || ler<float>(c, "Hp") <= 0 || !valor<bool>(chamar(b, "get_enabled"))) continue;
            bool nao = false;
            chamar(b, "set_enabled", {&nao});
            if (Obj* ag = ler<Obj*>(b, "agent"); vivo(ag) && valor<bool>(chamar(ag, "get_isOnNavMesh"))) chamar(ag, "ResetPath");
            desligados.push_back(b);
        }
    if (op.cegos || cegos) {
        for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All")))
            if (vivo(b))
                for (const char* c : {"visionRange", "earlyVisionRange", "hearingRange", "ouvirJogadorM"}) escalar(b, c, op.cegos ? 0.02f : 1);
        cegos = op.cegos;
    }
    if (op.bot_tam != 1 || tam != 1 || op.bot_cabeca != 1 || cab != 1) {
        for (Obj* c : combatentes()) {
            if (op.bot_tam != 1 || tam != 1) escala_t(transform(c), op.bot_tam);
            if (op.bot_cabeca != 1 || cab != 1) {
                Obj* an = componente(c, "UnityEngine.Animator");
                int osso = 10;  // HumanBodyBones.Head
                if (an && valor<bool>(chamar(an, "get_isHuman"))) escala_t(chamar(an, "GetBoneTransform", {&osso}), op.bot_cabeca);
            }
        }
        tam = op.bot_tam;
        cab = op.bot_cabeca;
    }
}

void cuidar_voadores() {
    for (auto& v : voadores) {
        if (!vivo(v.c)) { v.c = nullptr; continue; }
        v.alt = std::max(0.f, v.alt + v.vy * dt);
        v.vy -= 14 * dt;
        if (saindo || ler<float>(v.c, "Hp") <= 0) v.alt = 0;
        if (vivo(v.agente)) {  // a malha de navegação prende o bot ao chão; a altura dele é o baseOffset
            float b = v.base + v.alt;
            chamar(v.agente, "set_baseOffset", {&b});
        } else {
            V3 p = v.chao + V3{0, v.alt, 0};
            chamar(transform(v.c), "set_position", {&p});
        }
        if (v.fogos && v.vy < 1 && v.alt > 0) {  // explode no ponto mais alto
            V3 p = pos(v.c);
            float escala = 4;
            chamar_s("ExplosaoBR", "Criar", {&p, &escala});
            matar(v.c);
            v.fogos = false;
        }
        if (v.alt <= 0) v.c = nullptr;
    }
    std::erase_if(voadores, [](auto& v) { return !v.c; });
}

void cuidar_carro() {
    if (!op.nitro && !op.carro_vida && !op.carro_voa) return;
    for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos"))) {
        if (!vivo(v) || ler<Obj*>(v, "Motorista") != jogador || ler<bool>(v, "Destruido")) continue;
        if (op.carro_vida) por<float>(v, "Hp", 700);
        if (op.nitro)
            if (char* n = ref<char>(v, "nitro"))
                if (void* f = campo(classe("SuperHeroNitro.EstadoNitro"), "Carga01")) *(float*)(n + mono_field_get_offset(f) - 16) = 1;
        if (op.carro_voa && vivo(rig)) {
            float y = ler<float>(rig, "yaw") / RAD, p = ler<float>(rig, "pitch") / RAD;
            V3 f{sinf(y) * cosf(p), -sinf(p), cosf(y) * cosf(p)}, vel;
            if (tecla('W')) vel = f * op.carro_vel;
            if (tecla('S')) vel = f * -op.carro_vel;
            if (tecla(VK_SPACE)) vel.y += op.carro_vel * 0.5f;
            if (Obj* rb = ler<Obj*>(v, "rb"); vivo(rb)) chamar(rb, "set_linearVelocity", {&vel});
            por<V3>(v, "vel", vel);
        }
    }
}

void cuidar_mundo() {
    static float tempo = 1;
    float quer = GetTickCount64() < lento_ate ? 0.25f : op.tempo;
    if (quer != tempo) { tempo = quer; chamar_s("UnityEngine.Time", "set_timeScale", {&tempo}); }
    static bool zona = false;
    if (op.zona != zona) por_s<bool>("SafeZone", "Desligada", zona = op.zona);
    static std::pair<Obj*, float> fov_antes{};
    if (op.usar_fov && vivo(rig)) {
        if (fov_antes.first != rig) fov_antes = {rig, ler<float>(rig, "normalFov")};
        por<float>(rig, "normalFov", op.fov);
    } else if (fov_antes.first) {
        if (fov_antes.first == rig) por<float>(rig, "normalFov", fov_antes.second);
        fov_antes = {};
    }
}

#include "trolagem.h"

void montar_quadro(Obj* cam) {
    Quadro q;
    q.partida = vivo(eu);
    if (vivo(cam)) {
        q.vp = valor<Mat4>(chamar(cam, "get_projectionMatrix")) * valor<Mat4>(chamar(cam, "get_worldToCameraMatrix"));
        q.fov = valor<float>(chamar(cam, "get_fieldOfView"), 60);
        q.camera = true;
    }
    if (q.camera && q.partida) {
        V3 c = pos(cam), me = pos(eu);
        if (op.esp)
            for (Obj* a : combatentes()) {
                AlvoDesenho d;
                d.pe = pos(a);
                d.dist = (d.pe - me).mag();
                if (d.dist > op.esp_dist) continue;
                d.cabeca = valor<V3>(chamar(a, "get_HeadPosition"));
                d.nome = texto(ler<Obj*>(a, "displayName"));
                d.vida = ler<float>(a, "Hp") / std::max(1.f, ler<float>(a, "maxHp"));
                d.visivel = linha_livre(c, d.cabeca);
                if (op.arma)
                    if (Obj* i = componente(a, "WeaponInventory"))
                        if (Obj* w = chamar(i, "get_Current")) d.arma = texto(ler<Obj*>(w, "displayName"));
                q.alvos.push_back(std::move(d));
            }
        static std::vector<MarcaDesenho> marcas;  // muda devagar: atualiza 2x por segundo
        static float prox = 0;
        if (agora >= prox || agora < prox - 1) {
            prox = agora + 0.5f;
            marcas.clear();
            const unsigned cores[] = {IM_COL32(200, 200, 200, 255), IM_COL32(90, 170, 255, 255), IM_COL32(200, 110, 255, 255), IM_COL32(255, 190, 40, 255)};
            if (op.loot)
                for (Obj* l : lista(ler_s<Obj*>("WeaponPickup", "All"))) {
                    if (!vivo(l) || ler<bool>(l, "Taken")) continue;
                    int r = valor<int>(chamar(l, "get_Rarity"));
                    if (r < op.loot_min) continue;
                    V3 p = pos(l);
                    if ((p - me).mag() > op.loot_dist) continue;
                    marcas.push_back({p, texto(chamar(l, "get_Label")), cores[std::clamp(r, 0, 3)]});
                }
            if (op.carros)
                for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos")))
                    if (vivo(v) && !ler<bool>(v, "Destruido")) marcas.push_back({pos(v) + V3{0, 1, 0}, "Veículo", IM_COL32(80, 255, 160, 255)});
        }
        q.marcas = marcas;
    }
    std::lock_guard g(trava);
    quadro = std::move(q);
}

bool online() {
    if (wcsstr(GetCommandLineW(), L"-mp19") && !wcsstr(GetCommandLineW(), L"-semmp19")) return true;
    Obj* r = chamar_s("Royale.Ponte.MpPonte", "get_Ativo");
    return !r || valor<bool>(r) || ler_s<Obj*>("Combatant", "PortaMp");  // sem resposta = bloqueia
}

void zerar_opcoes() {
    bool esp = op.ver_fov;
    op = Opcoes{};
    tr = Troll{};
    lento_ate = 0;
    op.ver_fov = esp;
}


void tick() {
    static bool pronto = false;
    static bool entrada = false;
    if (!pronto) { preparar(); pronto = true; }
    agora = valor<float>(chamar_s("UnityEngine.Time", "get_time"));
    dt = std::min(0.1f, valor<float>(chamar_s("UnityEngine.Time", "get_unscaledDeltaTime")));

    if (bool b = online(); b != bloqueado) {
        if (b) zerar_opcoes();
        bloqueado = b;
    }
    if (saindo) zerar_opcoes();

    // Com o menu aberto, o jogo lê a entrada "de roteiro" (vazia) em vez do teclado e do mouse.
    if (bool m = menu_aberto && !saindo; m != entrada) por_s<bool>("GameInput", "Scripted", entrada = m);

    jogador = ler_s<Obj*>("JogadorBR", "Local");
    if (!vivo(jogador)) jogador = nullptr;
    static Obj* anterior = nullptr;
    if (jogador != anterior) {  // partida nova: os objetos antigos não existem mais
        originais.clear();
        voadores.clear();
        esquecer_trolagens();
        voando = false;
        anterior = jogador;
        if (jogador && !bloqueado) listar_armas();
    }
    auto parte = [](const char* n) { Obj* o = jogador ? ler<Obj*>(jogador, n) : nullptr; return vivo(o) ? o : nullptr; };
    eu = parte("combatant"), pc = parte("controller"), arma_obj = parte("gun"), rig = parte("camRig"), inv = parte("inventory");

    std::vector<std::function<void()>> fila;
    { std::lock_guard g(trava); fila.swap(acoes); }
    Obj* cam = chamar_s("UnityEngine.Camera", "get_main");
    if (eu && pc && rig && inv) {
        voar();
        cuidar_jogador();
        cuidar_arma();
        cuidar_bots();
        cuidar_voadores();
        cuidar_carro();
        cuidar_trolagens();
        mirar(cam, 180);
        auto agora_vai = std::move(depois);
        depois.clear();
        if (!bloqueado && !saindo)
            for (auto& f : agora_vai) f();
    } else {
        alvo_mira = nullptr;
        apertar_gatilho = false;
    }
    cuidar_mundo();
    cuidar_ambiente();
    if (!bloqueado && !saindo)
        for (auto& f : fila) f();
    montar_quadro(cam);

    std::lock_guard g(trava);
    resumo = bloqueado ? "BLOQUEADO: modo online detectado" : eu ? "Em partida" : "No lobby";
    if (saindo) {
        voltar_corpos();
        fim_linchamento();
        soltar_ganchos();
        limpo = true;
    }
}

// ------------------------------------------------------------ menu e ESP (thread de render)

bool projetar(const Mat4& m, V3 p, ImVec2 tela, ImVec2& s) {
    float x = m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12];
    float y = m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13];
    float w = m.m[3] * p.x + m.m[7] * p.y + m.m[11] * p.z + m.m[15];
    if (w < 0.1f) return false;
    s = {(x / w * 0.5f + 0.5f) * tela.x, (0.5f - y / w * 0.5f) * tela.y};
    return true;
}

void texto_meio(ImDrawList* d, ImVec2 p, unsigned cor, const std::string& s) {
    p.x -= ImGui::CalcTextSize(s.c_str()).x / 2;
    d->AddText({p.x + 1, p.y + 1}, IM_COL32(0, 0, 0, 200), s.c_str());
    d->AddText(p, cor, s.c_str());
}

void desenhar_esp(const Quadro& q) {
    if (bloqueado || !q.camera || !q.partida) return;
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    ImVec2 t = ImGui::GetIO().DisplaySize, meio{t.x / 2, t.y / 2};
    for (auto& a : q.alvos) {
        ImVec2 pe, cab;
        if (!projetar(q.vp, a.pe, t, pe) || !projetar(q.vp, a.cabeca + V3{0, 0.25f, 0}, t, cab)) continue;
        unsigned cor = a.visivel ? IM_COL32(70, 255, 110, 255) : IM_COL32(255, 80, 80, 255);
        float alt = std::max(6.f, pe.y - cab.y), larg = alt * 0.27f, cx = (pe.x + cab.x) / 2;
        if (op.caixa) {
            d->AddRect({cx - larg - 1, cab.y - 1}, {cx + larg + 1, pe.y + 1}, IM_COL32(0, 0, 0, 160));
            d->AddRect({cx - larg, cab.y}, {cx + larg, pe.y}, cor, 0, 0, 1.5f);
        }
        if (op.barra) {
            float v = std::clamp(a.vida, 0.f, 1.f), x = cx - larg - 6;
            d->AddRectFilled({x - 1, cab.y - 1}, {x + 4, pe.y + 1}, IM_COL32(0, 0, 0, 180));
            d->AddRectFilled({x, pe.y - alt * v}, {x + 3, pe.y}, IM_COL32((int)(255 * (1 - v)), (int)(255 * v), 40, 255));
        }
        if (op.ponto_cabeca) {
            ImVec2 h;
            if (projetar(q.vp, a.cabeca, t, h)) d->AddCircle(h, std::max(2.f, alt * 0.06f), cor);
        }
        if (op.linha) d->AddLine({meio.x, t.y}, pe, cor);
        char dist[32];
        snprintf(dist, sizeof dist, "%.0f m", a.dist);
        if (op.nome) texto_meio(d, {cx, cab.y - 17}, IM_COL32_WHITE, a.nome);
        texto_meio(d, {cx, pe.y + 2}, IM_COL32(220, 220, 220, 255), op.arma && !a.arma.empty() ? a.arma + " | " + dist : dist);
    }
    for (auto& m : q.marcas)
        if (ImVec2 s; projetar(q.vp, m.p, t, s)) texto_meio(d, s, m.cor, m.txt);
    if (op.ver_fov && (op.aim || op.aim_silencioso))
        d->AddCircle(meio, tanf(op.aim_fov / RAD) / tanf(q.fov / 2 / RAD) * meio.y, IM_COL32(255, 255, 255, 110), 64);
    if (op.cruz) {
        d->AddLine({meio.x - 7, meio.y}, {meio.x + 7, meio.y}, IM_COL32(0, 255, 180, 255), 1.5f);
        d->AddLine({meio.x, meio.y - 7}, {meio.x, meio.y + 7}, IM_COL32(0, 255, 180, 255), 1.5f);
    }
}

void botao(const char* nome, void (*f)()) { if (ImGui::Button(nome, {230, 0})) agendar([f] { if (eu) f(); else avisar("Entre em uma partida primeiro."); }); }

void desenhar_menu() {
    using namespace ImGui;
    std::string res, msg;
    std::vector<Item> armas, herois;
    { std::lock_guard g(trava); res = resumo; msg = mensagem; armas = armas_lista; herois = herois_lista; }
    SetNextWindowSize({560, 470}, ImGuiCond_FirstUseEver);
    SetNextWindowPos({60, 60}, ImGuiCond_FirstUseEver);
    Begin("Super Hero Royale | Trainer offline", nullptr, ImGuiWindowFlags_NoCollapse);
    TextColored(bloqueado ? ImVec4(1, .35f, .35f, 1) : ImVec4(.4f, 1, .6f, 1), "%s", res.c_str());
    SameLine();
    TextDisabled("INSERT menu | F4 foguete | F5 voar | F6 ESP | END sair");
    if (!msg.empty()) TextWrapped("%s", msg.c_str());
    BeginDisabled(bloqueado);
    if (BeginTabBar("abas")) {
        if (BeginTabItem("Jogador")) {
            Checkbox("Vida infinita", &op.vida);
            Checkbox("Voar e atravessar paredes (F5)", &op.voar);
            SliderFloat("Velocidade do voo", &op.voar_vel, 5, 150, "%.0f m/s");
            TextDisabled("WASD, Espaço sobe, Ctrl desce, Shift acelera");
            Separator();
            SliderFloat("Velocidade a pé", &op.vel, 1, 10, "%.1fx");
            SliderFloat("Altura do pulo", &op.pulo, 1, 40, "%.0fx");
            Checkbox("Jetpack infinito", &op.jet); SameLine(260); Checkbox("Jetpack sem teto", &op.jet_teto);
            Checkbox("Parede de gel infinita", &op.gel); SameLine(260); Checkbox("Kits e granadas infinitos", &op.itens);
            Checkbox("Imune a atordoamento", &op.sem_atordoar);
            botao("Colete 4 + capacete 4 + cura", proteger);
            SliderFloat("Seu tamanho", &op.tamanho, 0.2f, 6, "%.1fx");
            EndTabItem();
        }
        if (BeginTabItem("Armas")) {
            Checkbox("Munição infinita", &op.municao); SameLine(260); Checkbox("Recarga instantânea", &op.recarga);
            Checkbox("Sem espalhamento", &op.sem_espalhar); SameLine(260); Checkbox("Sem recuo", &op.sem_recuo);
            Checkbox("Todas automáticas", &op.auto_todas); SameLine(260); Checkbox("Matar com um tiro", &op.um_tiro);
            SliderFloat("Cadência", &op.cadencia, 1, 15, "%.1fx");
            SliderFloat("Dano", &op.dano, 1, 50, "%.0fx");
            botao("Chuva de armas", chuva_de_armas);
            SeparatorText("Pegar arma");
            if (armas.empty()) TextDisabled("A lista aparece dentro da partida.");
            BeginChild("armas");
            for (size_t i = 0; i < armas.size(); i++) {
                if (i % 3) SameLine();
                PushID((int)i);
                if (Button(armas[i].nome.c_str(), {165, 0})) agendar([id = armas[i].id] { dar_arma(id); });
                PopID();
            }
            EndChild();
            EndTabItem();
        }
        if (BeginTabItem("Mira")) {
            Checkbox("Aimbot", &op.aim); SameLine(260); Checkbox("Tiro teleguiado (silencioso)", &op.aim_silencioso);
            Checkbox("Disparo automático", &op.gatilho); SameLine(260); Checkbox("Só alvos visíveis", &op.aim_visivel);
            Combo("Parte do corpo", &op.aim_parte, "Cabeça\0Peito\0");
            Combo("Ativar com", &op.aim_tecla, "Botão direito\0Botão esquerdo\0Sempre\0");
            SliderFloat("Campo (graus)", &op.aim_fov, 1, 60, "%.0f");
            SliderFloat("Suavidade", &op.aim_suave, 1, 30, "%.0f");
            SliderFloat("Distância", &op.aim_dist, 20, 1000, "%.0f m");
            Checkbox("Mostrar círculo do campo", &op.ver_fov);
            EndTabItem();
        }
        if (BeginTabItem("ESP")) {
            Checkbox("Ligar ESP (F6)", &op.esp);
            TextDisabled("Verde: visível. Vermelho: atrás de algo.");
            Checkbox("Caixa", &op.caixa); SameLine(180); Checkbox("Vida", &op.barra); SameLine(340); Checkbox("Nome", &op.nome);
            Checkbox("Arma", &op.arma); SameLine(180); Checkbox("Linhas", &op.linha); SameLine(340); Checkbox("Cabeça", &op.ponto_cabeca);
            SliderFloat("Distância##esp", &op.esp_dist, 50, 2000, "%.0f m");
            Separator();
            Checkbox("Itens no chão", &op.loot); SameLine(180); Checkbox("Veículos", &op.carros); SameLine(340); Checkbox("Cruz na tela", &op.cruz);
            Combo("Raridade mínima", &op.loot_min, "Comum\0Média\0Rara\0Lendária\0");
            SliderFloat("Distância dos itens", &op.loot_dist, 20, 600, "%.0f m");
            EndTabItem();
        }
        if (BeginTabItem("Bots")) {
            Checkbox("Congelar bots", &op.congelar); SameLine(260); Checkbox("Bots quase cegos e surdos", &op.cegos);
            SliderFloat("Tamanho dos bots", &op.bot_tam, 0.2f, 6, "%.1fx");
            SliderFloat("Cabeção", &op.bot_cabeca, 0.3f, 6, "%.1fx");
            botao("Trazer todos para a minha frente", trazer_todos); SameLine(); botao("Lançar todos para o céu", lancar_todos);
            botao("Ir até o inimigo mais perto", ir_ao_mais_perto); SameLine(); botao("Eliminar todos", matar_todos);
            EndTabItem();
        }
        if (BeginTabItem("TROLL")) {
            const char* formas = "Normal\0Panqueca\0Palito\0Folha de papel\0Ponta-cabeça\0Deitado\0Pião\0Hélice\0Quicando\0Gelatina\0Dançando\0Bolota\0";
            BeginChild("troll");
            SeparatorText("Vitória instantânea");
            PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.50f, 0.05f, 1));
            botao("GANHAR: fugir pela luz", vitoria_fuga); SameLine(); botao("GANHAR: 1º lugar", vitoria_classica);
            PopStyleColor();
            SeparatorText("Sua arma");
            Combo("Tiro especial", &tr.tiro, "Normal\0Explosivo\0Teleporta você\0Cria parede de gel\0Fumaça\0Solta granada\0Cai um carro\0Troca de lugar com o bot\0Lança o bot ao céu\0Encolhe\0Agiganta\0Puxa o bot\0");
            Checkbox("Abates explodem", &tr.abate_explode); SameLine(260); Checkbox("Câmera lenta no abate", &tr.lento_no_abate);
            Checkbox("Quem me acerta explode", &tr.espelho); SameLine(260); Checkbox("Chuva de granadas nos bots", &tr.chuva_granadas);
            SeparatorText("Corpos");
            Combo("Forma dos bots", &tr.forma, formas);
            Combo("Sua forma", &tr.minha_forma, formas);
            Combo("Formação dos bots", &tr.formacao, "Livre\0Órbita em volta de mim\0Trenzinho\0Escudo humano\0Meu exército\0");
            SliderFloat("Mãos dos bots", &tr.maos, 0.1f, 8, "%.1fx");
            SliderFloat("Pés dos bots", &tr.pes, 0.1f, 8, "%.1fx");
            SliderFloat("Sua cabeça", &tr.minha_cabeca, 0.1f, 8, "%.1fx");
            SeparatorText("Um clique (F11 repete a última)");
            BeginDisabled(res != "Em partida");
            int n = 0;
            for (auto& x : trolagens) {
                if (n++ % 2) SameLine();
                if (Button(x.nome, {230, 0})) agendar([f = x.f] { if (eu) { f(); ultima = f; } });
            }
            botao("Parar linchamento", fim_linchamento); SameLine(); botao("Tamanhos normais", tamanhos_normais);
            botao("15 raptores (adianta o relógio)", raptores); SameLine(); botao("+50 abates (conta no perfil)", mais_abates);
            static char txt[64] = "EU SOU O DONO DO JOGO";
            InputText("Texto", txt, sizeof txt);
            if (Button("Mostrar na tela do jogo", {230, 0})) agendar([s = std::string(txt)] { hud(s); });
            SameLine();
            if (Button("Dar este nome a todos", {230, 0})) agendar([s = std::string(txt)] { if (eu) renomear_todos(s); });
            EndDisabled();
            SeparatorText("Ambiente");
            Checkbox("MODO CAOS", &tr.caos); SameLine(); SliderFloat("segundos", &tr.caos_s, 2, 30, "%.0f");
            TextDisabled("Solta uma trollagem aleatória de tempos em tempos.");
            Checkbox("Balada (luzes)", &tr.balada); SameLine(180); Checkbox("Bêbado", &tr.bebado); SameLine(300); Checkbox("Beyblade", &tr.beyblade); SameLine(420); Checkbox("Terremoto", &tr.tremor);
            SliderFloat("Sua gravidade", &tr.gravidade, 0.05f, 3, "%.2fx");
            SliderFloat("Gravidade dos carros", &tr.gravidade_mundo, -0.5f, 3, "%.2fx");
            SliderFloat("Tom dos sons", &tr.tom, 0.3f, 2.5f, "%.1fx");
            TextDisabled("Esquilo para a direita, demônio para a esquerda. Ctrl+clique digita o valor.");
            if (Button("Desligar todas as trollagens", {230, 0})) tr = Troll{};
            EndChild();
            EndTabItem();
        }
        if (BeginTabItem("Heróis")) {
            TextWrapped("Troca o seu personagem na partida atual, incluindo os que o lobby esconde. Não altera o seu perfil.");
            for (size_t i = 0; i < herois.size(); i++) {
                if (i % 3) SameLine();
                PushID((int)i);
                if (Button(herois[i].nome.c_str(), {165, 32})) agendar([id = herois[i].id] { virar_heroi(id); });
                PopID();
            }
            SeparatorText("Perfil (grava no seu save)");
            if (Button("+10.000 de ouro", {230, 0})) agendar(dar_ouro);
            EndTabItem();
        }
        if (BeginTabItem("Mundo")) {
            SliderFloat("Velocidade do tempo", &op.tempo, 0.1f, 4, "%.1fx");
            Checkbox("Desligar a zona", &op.zona);
            Checkbox("Campo de visão", &op.usar_fov); SameLine(); SliderFloat("##fov", &op.fov, 40, 130, "%.0f");
            botao("Puxar itens até mim", puxar_loot);
            TextDisabled("Usa a raridade mínima da aba ESP, até 40 itens.");
            SeparatorText("Veículos");
            Checkbox("Nitro infinito", &op.nitro); SameLine(180); Checkbox("Carro indestrutível", &op.carro_vida); SameLine(380); Checkbox("Carro voador", &op.carro_voa);
            SliderFloat("Velocidade do carro voador", &op.carro_vel, 10, 150, "%.0f m/s");
            botao("Trazer veículo mais perto", trazer_carro); SameLine(); botao("Explodir todos os veículos", explodir_carros);
            EndTabItem();
        }
        EndTabBar();
    }
    EndDisabled();
    End();
}

// ------------------------------------------------------------ D3D11 e janela

using FnPresent = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using FnPresent1 = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using FnResize = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
FnPresent present_orig;
FnPresent1 present1_orig;
FnResize resize_orig;
BOOL(WINAPI* clip_orig)(const RECT*);
BOOL(WINAPI* setpos_orig)(int, int);
WNDPROC wnd_orig;
ID3D11Device* dev;
ID3D11DeviceContext* ctx;
ID3D11RenderTargetView* rtv;
std::atomic<bool> tick_pendente{false};
std::atomic<int> dentro{0};  // chamadas em andamento nos ganchos de render e janela

// O jogo prende o mouse no centro; com o menu aberto, isso é ignorado.
BOOL WINAPI clip_novo(const RECT* r) { return clip_orig(menu_aberto ? nullptr : r); }
BOOL WINAPI setpos_novo(int x, int y) { return menu_aberto ? TRUE : setpos_orig(x, y); }

LRESULT CALLBACK wnd_novo(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TICK) {
        tick_pendente = false;
        static bool em_tick = false;
        if (!limpo && !em_tick) {
            em_tick = true;
            tick();
            em_tick = false;
        }
        return 0;
    }
    if (m == WM_KEYDOWN && !(l & (1 << 30)) && !saindo) {
        if (w == VK_INSERT) { menu_aberto = !menu_aberto; if (menu_aberto) clip_orig(nullptr); }
        if (w == VK_F5 && !bloqueado) op.voar = !op.voar;
        if (w == VK_F6 && !bloqueado) op.esp = !op.esp;
        if (w == VK_F4 && !bloqueado) agendar([] { if (eu) foguete(); });
        if (w == VK_F11 && !bloqueado) agendar([] { if (eu && ultima) ultima(); });
        if (w == VK_END) { menu_aberto = false; saindo = true; }
    }
    if (menu_aberto) {
        { std::lock_guard g(trava_imgui); if (ImGui::GetCurrentContext()) ImGui_ImplWin32_WndProcHandler(h, m, w, l); }
        if (m == WM_INPUT) return DefWindowProcW(h, m, w, l);
        if ((m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) || m == WM_KEYDOWN || m == WM_CHAR) return 0;
    }
    return CallWindowProcW(wnd_orig, h, m, w, l);
}

void desenhar(IDXGISwapChain* sc) {
    if (limpo) return;
    if (!dev) {
        DXGI_SWAP_CHAIN_DESC d;
        if (FAILED(sc->GetDesc(&d)) || FAILED(sc->GetDevice(IID_PPV_ARGS(&dev)))) return;
        dev->GetImmediateContext(&ctx);
        janela = d.OutputWindow;
        std::lock_guard g(trava_imgui);
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 17)) io.Fonts->AddFontDefault();
        ImGui::StyleColorsDark();
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 8; s.FrameRounding = 5; s.GrabRounding = 5; s.TabRounding = 5;
        s.Colors[ImGuiCol_WindowBg] = {0.07f, 0.08f, 0.11f, 0.96f};
        s.Colors[ImGuiCol_TitleBgActive] = s.Colors[ImGuiCol_TabSelected] = s.Colors[ImGuiCol_Button] = {0.12f, 0.42f, 0.40f, 1};
        s.Colors[ImGuiCol_CheckMark] = s.Colors[ImGuiCol_SliderGrab] = {0.25f, 0.95f, 0.80f, 1};
        ImGui_ImplWin32_Init(janela);
        ImGui_ImplDX11_Init(dev, ctx);
        ImGui::GetPlatformIO().Platform_SetImeDataFn = nullptr;  // mandaria mensagem à thread principal com a trava presa
        wnd_orig = (WNDPROC)SetWindowLongPtrW(janela, GWLP_WNDPROC, (LONG_PTR)wnd_novo);
    }
    if (!tick_pendente.exchange(true) && !PostMessageW(janela, WM_TICK, 0, 0)) tick_pendente = false;
    if (!rtv) {
        ID3D11Texture2D* b = nullptr;
        if (FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&b)))) return;
        dev->CreateRenderTargetView(b, nullptr, &rtv);
        b->Release();
        if (!rtv) return;
    }
    Quadro q;
    { std::lock_guard g(trava); q = quadro; }
    std::lock_guard g(trava_imgui);
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::GetIO().MouseDrawCursor = menu_aberto;
    ImGui::NewFrame();
    desenhar_esp(q);
    if (menu_aberto) desenhar_menu();
    ImGui::Render();
    ID3D11RenderTargetView* antes[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* prof = nullptr;
    ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, antes, &prof);
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, antes, prof);
    for (auto* r : antes) if (r) r->Release();
    if (prof) prof->Release();
}

thread_local bool no_present = false;  // Present pode chamar Present1 por dentro
template <class F> HRESULT apresentar(IDXGISwapChain* sc, UINT flags, F f) {
    if (no_present) return f();
    dentro++;
    no_present = true;
    if (!(flags & DXGI_PRESENT_TEST)) desenhar(sc);
    HRESULT r = f();
    no_present = false;
    dentro--;
    return r;
}
HRESULT STDMETHODCALLTYPE present_novo(IDXGISwapChain* s, UINT a, UINT b) {
    return apresentar(s, b, [&] { return present_orig(s, a, b); });
}
HRESULT STDMETHODCALLTYPE present1_novo(IDXGISwapChain1* s, UINT a, UINT b, const DXGI_PRESENT_PARAMETERS* p) {
    return apresentar(s, b, [&] { return present1_orig(s, a, b, p); });
}
HRESULT STDMETHODCALLTYPE resize_novo(IDXGISwapChain* s, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl) {
    dentro++;
    if (rtv) { rtv->Release(); rtv = nullptr; }
    HRESULT r = resize_orig(s, n, w, h, f, fl);
    dentro--;
    return r;
}

bool ganchos_d3d() {
    HWND h = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr, nullptr, nullptr);
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = h;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dv = nullptr;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dv, nullptr, nullptr);
    bool ok = false;
    if (SUCCEEDED(hr)) {
        void** vt = *(void***)sc;
        ok = MH_CreateHook(vt[8], (void*)present_novo, (void**)&present_orig) == MH_OK &&
             MH_CreateHook(vt[13], (void*)resize_novo, (void**)&resize_orig) == MH_OK;
        if (IDXGISwapChain1* s1 = nullptr; SUCCEEDED(sc->QueryInterface(IID_PPV_ARGS(&s1)))) {
            MH_CreateHook((*(void***)s1)[22], (void*)present1_novo, (void**)&present1_orig);
            s1->Release();
        }
        sc->Release();
        dv->Release();
    }
    DestroyWindow(h);
    return ok && MH_CreateHook((void*)ClipCursor, (void*)clip_novo, (void**)&clip_orig) == MH_OK &&
           MH_CreateHook((void*)SetCursorPos, (void*)setpos_novo, (void**)&setpos_orig) == MH_OK && MH_EnableHook(MH_ALL_HOOKS) == MH_OK;
}

DWORD WINAPI principal(void*) {
    bool mono_ok = mono::iniciar(), mh = MH_Initialize() == MH_OK;
    if (!mono_ok || !mh || !GetModuleHandleW(L"d3d11.dll") || !ganchos_d3d()) {
        if (mh) MH_Uninitialize();
        MessageBoxW(nullptr, L"Não consegui iniciar. Injete no Prototype.exe, aberto em D3D11 (pelo launcher ou JogarSuperHero).",
                    L"Super Hero Trainer", MB_ICONERROR);
        FreeLibraryAndExitThread(eu_dll, 1);
    }
    while (!limpo) Sleep(50);  // END: o tick final devolve tudo ao normal
    SetWindowLongPtrW(janela, GWLP_WNDPROC, (LONG_PTR)wnd_orig);
    MH_DisableHook(MH_ALL_HOOKS);
    do Sleep(300); while (dentro);
    {
        std::lock_guard g(trava_imgui);
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    if (rtv) rtv->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    MH_Uninitialize();
    FreeLibraryAndExitThread(eu_dll, 0);
}

BOOL APIENTRY DllMain(HMODULE m, DWORD motivo, void*) {
    if (motivo == DLL_PROCESS_ATTACH) {
        eu_dll = m;
        DisableThreadLibraryCalls(m);
        if (HANDLE t = CreateThread(nullptr, 0, principal, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return TRUE;
}
