// Trollagens e vitória instantânea. Incluído no meio de trainer.cpp; tudo roda na thread principal.
#pragma once

struct Cor { float r, g, b, a; };

float sorte(float a, float b) { return a + (b - a) * (rand() / (float)RAND_MAX); }
void hud(const std::string& s) { chamar_s("HudBR", "Aviso", {str(s.c_str())}); }
std::string nome_de(Obj* c) { return texto(ler<Obj*>(c, "displayName")); }
Obj* tipo_de(const char* cls) {
    Klass k = classe(cls);
    return k ? mono_type_get_object(mono_domain_get(), mono_class_get_type(k)) : nullptr;
}
// Visita todos os objetos de um tipo. O volatile mantém o array na pilha, onde o GC o enxerga.
template <class F> void cada(const char* cls, F f) {
    Obj* t = tipo_de(cls);
    Obj* volatile arr = t ? chamar_s("UnityEngine.Resources", "FindObjectsOfTypeAll", {t}) : nullptr;
    for (Obj* o : array(arr))
        if (vivo(o)) f(o);
    (void)arr;
}

std::vector<Obj*> bots_perto(size_t max) {
    auto l = combatentes();
    std::vector<std::pair<float, Obj*>> d;
    V3 p = pos(eu);
    for (Obj* c : l) d.push_back({(pos(c) - p).mag(), c});
    std::ranges::sort(d);
    l.clear();
    for (auto& x : d)
        if (l.size() < max) l.push_back(x.second);
    return l;
}
Obj* bot_sorteado() {
    auto l = combatentes();
    return l.empty() ? nullptr : l[rand() % l.size()];
}

// ---------------------------------------------------- efeitos básicos

void explodir(V3 p, float raio) {
    float escala = raio / 3;
    chamar_s("ExplosaoBR", "Criar", {&p, &escala});
    for (Obj* c : combatentes())
        if ((pos(c) - p).mag() < raio) matar(c);
}
void granada(V3 origem, V3 vel) { chamar_s("GranadaFF", "Throw", {eu, &origem, &vel, nullptr}); }
void parede_gel(V3 p, V3 lado) { chamar_s("GlooWall", "Spawn", {&p, &lado, eu}); }
void fumaca(V3 p) { chamar_s("FumacaNuvem", "Abrir", {&p, eu}); }
void multiplicar_tamanho(Obj* c, float k) {
    Obj* t = transform(c);
    if (t) escala_t(t, std::clamp(valor<V3>(chamar(t, "get_localScale"), {1, 1, 1}).x * k, 0.1f, 12.f));
}
void soltar_carro(Obj* v, V3 p, V3 vel) {
    bool nao = false;
    Obj* rb = ler<Obj*>(v, "rb");
    chamar(transform(v), "set_position", {&p});
    if (!vivo(rb)) return;
    chamar(rb, "set_isKinematic", {&nao});
    chamar(rb, "set_position", {&p});
    chamar(rb, "set_linearVelocity", {&vel});
    V3 giro{sorte(-4, 4), sorte(-4, 4), sorte(-4, 4)};
    chamar(rb, "set_angularVelocity", {&giro});
}
std::vector<Obj*> carros_livres() {
    std::vector<Obj*> r;
    for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos")))
        if (vivo(v) && !ler<bool>(v, "Destruido") && !vivo(ler<Obj*>(v, "Motorista"))) r.push_back(v);
    return r;
}

// ---------------------------------------------------- tiro especial

void efeito_no_mundo(V3 p) {
    if (!eu || !pc) return;
    switch (tr.tiro) {
        case T_EXPLOSIVO: explodir(p, 5); break;
        case T_TELEPORTE: ir_para(p + V3{0, 0.6f, 0} - frente() * 0.8f); break;
        case T_GEL: parede_gel(p, frente()); break;
        case T_FUMACA: fumaca(p); break;
        case T_GRANADA: granada(p + V3{0, 1, 0}, {sorte(-2, 2), 5, sorte(-2, 2)}); break;
        case T_CARRO: {
            auto l = carros_livres();
            if (!l.empty()) soltar_carro(l[rand() % l.size()], p + V3{0, 14, 0}, {0, -12, 0});
        }
    }
}
void efeito_no_bot(Obj* c) {
    if (!vivo(c) || !eu) return;
    switch (tr.tiro) {
        case T_TROCAR: { V3 a = pos(eu), b = pos(c); mover_bot(c, a); ir_para(b + V3{0, 0.3f, 0}); break; }
        case T_CEU: lancar(c, false); break;
        case T_ENCOLHER: multiplicar_tamanho(c, 0.6f); break;
        case T_AGIGANTAR: multiplicar_tamanho(c, 1.5f); break;
        case T_PUXAR: mover_bot(c, pos(eu) + frente() * 2.5f); break;
    }
}

// ---------------------------------------------------- vitória

Obj* partida_valendo() {
    Obj* m = ler_s<Obj*>("MatchManager", "Instance");
    if (!eu || !vivo(m) || ler<int>(m, "Current") != 1 || ler<float>(eu, "Hp") <= 0) return avisar("Precisa estar vivo e com a partida valendo."), nullptr;
    if (valor<bool>(chamar(m, "get_DropPhase"))) return avisar("Espere sair do avião e pousar."), nullptr;
    return m;
}

// Termina em 1º lugar pela regra clássica.
void vitoria_classica() {
    Obj* m = partida_valendo();
    if (!m) return;
    matar_todos();
    if (ler<int>(m, "Current") == 1) {  // no modo dos sinos, ficar sozinho não encerra
        por_obj(m, "Winner", eu);
        por<int>(m, "PlayerPlacement", 1);
        chamar(m, "End");
    }
    avisar("VITÓRIA! #1");
}

// No modo dos sinos, ganhar é fugir pela luz: abre o último sino com saída (maior multiplicador) e foge na hora.
void vitoria_fuga() {
    Obj* m = partida_valendo();
    if (!m) return;
    Obj* j = ler_s<Obj*>("BadaladasJogo", "Instancia");
    Obj* relogio = vivo(j) ? ler<Obj*>(j, "Relogio") : nullptr;
    Obj* noite = ler<Obj*>(relogio, "Noite");
    if (!noite || ler<bool>(j, "fugiu") || ler<bool>(j, "apagado")) return avisar("Este modo não tem fuga pela luz. Use a vitória #1.");
    int sino = ler<int>(ler<Obj*>(noite, "sinos"), "_size") - 1;
    while (sino >= 0 && !valor<bool>(chamar(relogio, "TemSaida", {&sino}))) sino--;
    Klass k = classe("SuperHeroBadaladas.EventoRelogio");
    if (sino < 0 || !k) return avisar("Não achei um sino com saída. Use a vitória #1.");
    double t = ler<float>(m, "MatchTime");
    chamar(j, "GarantirPontos");
    chamar(ler<Obj*>(j, "sinosAbertos"), "Remove", {&sino});
    chamar(ler<Obj*>(j, "sinosForcados"), "Add", {&sino});
    Obj* ev = mono_object_new(mono_domain_get(), k);
    por<int>(ev, "tipo", 1);  // EventoSino.Abriu
    por<int>(ev, "sino", sino);
    por<double>(ev, "horaS", t);
    chamar(j, "Tratar", {mono_object_unbox(ev), &t});
    Obj* luz = nullptr;
    for (Obj* l : lista(ler<Obj*>(j, "luzes")))
        if (vivo(l) && ler<int>(l, "Sino") == sino) luz = l;
    if (!luz) return avisar("O jogo não abriu nenhuma luz. Use a vitória #1.");
    chamar(j, "Fugir", {luz, &t});
    avisar("FUGIU! Vitória com o maior multiplicador.");
}

// ---------------------------------------------------- trollagens de um clique

void thanos() {
    auto l = combatentes();
    for (size_t i = l.size(); i > 1; i--) std::swap(l[i - 1], l[rand() % i]);
    for (size_t i = 0; i < l.size() / 2; i++) matar(l[i]);
    hud("*ESTALO* METADE DO LOBBY VIROU PÓ");
}
void roleta() {
    if (Obj* c = bot_sorteado()) {
        hud("ROLETA RUSSA: ADEUS, " + nome_de(c));
        V3 p = pos(c);
        float e = 2;
        chamar_s("ExplosaoBR", "Criar", {&p, &e});
        matar(c);
    }
}
void fogos_humanos() {
    for (Obj* c : bots_perto(30)) lancar(c, true);
    hud("FELIZ ANO NOVO!");
}
void prender_no_gel() {
    for (Obj* c : bots_perto(10))
        for (V3 d : {V3{1, 0, 0}, V3{-1, 0, 0}, V3{0, 0, 1}, V3{0, 0, -1}}) parede_gel(pos(c) + d * 1.4f, d);
}
void fumaca_em_todos() { for (Obj* c : bots_perto(12)) fumaca(pos(c)); }
void granada_em_todos() { for (Obj* c : bots_perto(30)) granada(pos(c) + V3{0, 10, 0}, {0, -4, 0}); }
void carros_malucos() { for (Obj* v : carros_livres()) soltar_carro(v, pos(v) + V3{0, 1, 0}, {sorte(-12, 12), sorte(12, 28), sorte(-12, 12)}); }
void chuva_de_carros() {
    V3 c = pos(eu) + frente() * 14;
    int n = 0;
    for (Obj* v : carros_livres())
        if (n++ < 15) soltar_carro(v, c + V3{sorte(-10, 10), 18.f + n * 4, sorte(-10, 10)}, {0, -5, 0});
    hud("PREVISÃO DO TEMPO: CARROS");
}
void buzinaco() { for (Obj* v : lista(ler_s<Obj*>("Veiculo", "Todos"))) if (vivo(v)) chamar(v, "Buzinar"); }
void embaralhar() {
    auto l = combatentes();
    std::vector<V3> p;
    for (Obj* c : l) p.push_back(pos(c));
    for (size_t i = 0; i < l.size(); i++) mover_bot(l[i], p[(i + 1) % l.size()]);
    hud("DANÇA DAS CADEIRAS!");
}
void tamanhos_aleatorios() { for (Obj* c : combatentes()) escala_t(transform(c), sorte(0.3f, 3.5f)); }
void tamanhos_normais() { for (Obj* c : combatentes()) escala_t(transform(c), 1); }
void nomes_zoados() {
    static const char* n[] = {"Zé da Manga", "Tiozão do Pavê", "Bot Triste", "Wi-Fi do Vizinho", "Cuscuz Nuclear", "Dona Florinda", "Lag Humano", "Pão de Queijo",
                              "Mira de Batata", "CLT Cansado", "Capivara Tática", "Boleto Vencido", "Vovó Gamer", "Sem Internet", "Coxinha Suprema", "Estagiário"};
    int i = rand();
    for (Obj* c : combatentes()) por_obj(c, "displayName", str(n[i++ % std::size(n)]));
}
void renomear_todos(const std::string& s) { for (Obj* c : combatentes()) por_obj(c, "displayName", str(s.c_str())); }
void linchamento() {
    if (Obj* c = bot_sorteado()) {
        por_s_obj("BotBrain", "TesteAlvo", c);
        hud("TODOS CONTRA " + nome_de(c) + "!");
    }
}
void fim_linchamento() { por_s_obj("BotBrain", "TesteAlvo", nullptr); }
void foguete() {
    V3 v = frente() * 25 + V3{0, 22, 0};
    if (pc && !voando) chamar(pc, "Lancar", {&v});
}
void cacador() {
    Obj* c = bot_sorteado();
    if (c) avisar(valor<bool>(chamar_s("CacadorJogo", "LancarPeloDiretor", {c, str("trainer")})) ? "Caçador atrás de " + nome_de(c) : "O Caçador não está disponível nesta partida.");
}
void chuva_suprimentos() {
    Obj* d = ler_s<Obj*>("DangerJogo", "Instancia");
    if (!vivo(d)) return avisar("Sem chuva de suprimentos nesta partida.");
    por<bool>(d, "ChuvaLancada", false);
    avisar("Caixas caindo: " + std::to_string(valor<int>(chamar(d, "LancarChuva"))));
}
// O jogo só solta raptores a partir de 10:30 de partida, então adianta o relógio.
void raptores() {
    Obj* m = partida_valendo();
    if (!m) return;
    if (ler<float>(m, "MatchTime") < 631) por<float>(m, "MatchTime", 631);
    cada("InvasaoRaptores", [](Obj* r) {
        Obj* onda = ler<Obj*>(r, "onda");
        if (onda) por<int>(onda, "quantidade", ler<int>(onda, "Nascidos") + 15);
    });
    avisar("15 raptores a caminho. Eles nascem longe, fora da sua vista.");
}
void tocar_sino() {
    Obj* j = ler_s<Obj*>("BadaladasJogo", "Instancia");
    int batidas = 3, timbre = rand() % 5;
    float volume = 1;
    if (vivo(j)) chamar_s("SinoSom", "Tocar", {j, &batidas, &volume, &timbre});
}
void mais_abates() { por<int>(eu, "Kills", ler<int>(eu, "Kills") + 50); }

struct Trolagem { const char* nome; void (*f)(); };
const Trolagem trolagens[] = {
    {"Estalo do Thanos", thanos}, {"Roleta russa", roleta}, {"Fogos de artifício humanos", fogos_humanos},
    {"Prender todos no gel", prender_no_gel}, {"Fumaça em todos", fumaca_em_todos}, {"Granada na cabeça de todos", granada_em_todos},
    {"Carros malucos", carros_malucos}, {"Chuva de carros", chuva_de_carros}, {"Buzinaço", buzinaco},
    {"Dança das cadeiras", embaralhar}, {"Tamanhos aleatórios", tamanhos_aleatorios}, {"Nomes zoados", nomes_zoados},
    {"Linchar um azarado", linchamento}, {"Caçador atrás de um bot", cacador}, {"Chuva de suprimentos", chuva_suprimentos},
    {"Tocar o sino", tocar_sino}, {"Lançar todos para o céu", lancar_todos}, {"Trazer todos", trazer_todos},
    {"Me lançar como foguete (F4)", foguete}, {"Chuva de armas", chuva_de_armas},
};

// ---------------------------------------------------- formas do corpo

Quat eixo(V3 e, float graus) {
    float a = graus / RAD / 2, s = sinf(a);
    return {e.x * s, e.y * s, e.z * s, cosf(a)};
}
Quat vezes(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

struct Corpo { Obj *animador, *t; unsigned h; V3 p; Quat r; V3 s; };
std::map<Obj*, Corpo> corpos;  // valores originais do modelo de cada combatente
float relogio_troll = 0;

void voltar_corpo(Corpo& c) {
    if (vivo(c.t)) {
        chamar(c.t, "set_localPosition", {&c.p});
        chamar(c.t, "set_localRotation", {&c.r});
        chamar(c.t, "set_localScale", {&c.s});
    }
    mono_gchandle_free(c.h);
}
void deformar(Obj* c, Obj* animador, int forma, float fase) {
    auto it = corpos.find(c);
    if (it != corpos.end() && (!forma || it->second.animador != animador)) {
        voltar_corpo(it->second);
        corpos.erase(it);
        it = corpos.end();
    }
    if (!forma || !vivo(animador)) return;
    if (it == corpos.end()) {
        Obj* t = transform(animador);
        if (!t || t == transform(c)) return;
        Corpo n{animador, t, mono_gchandle_new(t, 0)};
        n.p = valor<V3>(chamar(t, "get_localPosition"));
        n.r = valor<Quat>(chamar(t, "get_localRotation"));
        n.s = valor<V3>(chamar(t, "get_localScale"), {1, 1, 1});
        it = corpos.emplace(c, n).first;
    }
    Corpo& k = it->second;
    float q = relogio_troll + fase, onda = sinf(q * 5);
    V3 p, s{1, 1, 1};
    Quat r;
    switch (forma) {
        case 1: s = {1.7f, 0.12f, 1.7f}; break;                                    // panqueca
        case 2: s = {0.3f, 2.4f, 0.3f}; break;                                     // palito
        case 3: s = {1, 1, 0.03f}; break;                                          // papel
        case 4: r = eixo({0, 0, 1}, 180); p.y = 1.8f; break;                       // ponta-cabeça
        case 5: r = eixo({1, 0, 0}, -90); p.y = 0.25f; break;                      // deitado
        case 6: r = eixo({0, 1, 0}, q * 900); break;                               // pião
        case 7: r = eixo({0, 0, 1}, q * 500); p = {sinf(q * 500 / RAD) * 0.9f, 0.9f - cosf(q * 500 / RAD) * 0.9f, 0}; break;  // hélice
        case 8: p.y = fabsf(onda) * 2.2f; break;                                   // quicando
        case 9: s = {1 + onda * 0.35f, 1 - onda * 0.35f, 1 + onda * 0.35f}; break; // gelatina
        case 10: p = {onda * 0.5f, 0, 0}; r = eixo({0, 0, 1}, onda * 25); break;   // dançando
        case 11: s = {2.4f, 0.8f, 2.4f}; break;                                    // bolota
    }
    p = k.p + p;
    r = vezes(k.r, r);
    s = {k.s.x * s.x, k.s.y * s.y, k.s.z * s.z};
    chamar(k.t, "set_localPosition", {&p});
    chamar(k.t, "set_localRotation", {&r});
    chamar(k.t, "set_localScale", {&s});
}
void voltar_corpos() {
    for (auto& [c, k] : corpos) voltar_corpo(k);
    corpos.clear();
}

void ossos(Obj* animador, std::initializer_list<int> quais, float s) {
    if (!vivo(animador) || !valor<bool>(chamar(animador, "get_isHuman"))) return;
    for (int o : quais) escala_t(chamar(animador, "GetBoneTransform", {&o}), s);
}

// ---------------------------------------------------- rotinas contínuas

struct Luz { Obj* l; unsigned h; Cor cor; };
std::vector<Luz> luzes_balada;
void balada() {
    if (tr.balada && luzes_balada.empty())
        cada("UnityEngine.Light", [](Obj* l) {
            if (luzes_balada.size() < 300) luzes_balada.push_back({l, mono_gchandle_new(l, 0), valor<Cor>(chamar(l, "get_color"), {1, 1, 1, 1})});
        });
    static ULONGLONG prox = 0;
    if (!tr.balada) {
        for (auto& l : luzes_balada) {
            if (vivo(l.l)) chamar(l.l, "set_color", {&l.cor});
            mono_gchandle_free(l.h);
        }
        luzes_balada.clear();
    } else if (GetTickCount64() >= prox) {
        prox = GetTickCount64() + 120;
        for (size_t i = 0; i < luzes_balada.size(); i++) {
            float h = relogio_troll * 4 + i * 0.7f;
            Cor c{0.5f + 0.5f * sinf(h), 0.5f + 0.5f * sinf(h + 2.1f), 0.5f + 0.5f * sinf(h + 4.2f), 1};
            if (vivo(luzes_balada[i].l)) chamar(luzes_balada[i].l, "set_color", {&c});
        }
    }
}

void tom_dos_sons() {
    static std::map<int, float> antes;  // por InstanceID
    static ULONGLONG prox = 0;
    if (tr.tom == 1 && antes.empty()) return;
    if (tr.tom != 1 && GetTickCount64() < prox) return;
    prox = GetTickCount64() + 1000;
    cada("UnityEngine.AudioSource", [](Obj* a) {
        int id = valor<int>(chamar(a, "GetInstanceID"));
        auto it = antes.find(id);
        if (tr.tom == 1 && it == antes.end()) return;
        if (it == antes.end()) it = antes.emplace(id, valor<float>(chamar(a, "get_pitch"), 1)).first;
        float p = it->second * tr.tom;
        chamar(a, "set_pitch", {&p});
    });
    if (tr.tom == 1) antes.clear();
}

void formacao() {
    static std::vector<V3> trilha;
    V3 p = pos(eu), f = frente(), lado{f.z, 0, -f.x};
    if (tr.formacao != 2) trilha.clear();
    else if (trilha.empty() || (trilha.front() - p).mag() > 0.4f) trilha.insert(trilha.begin(), p);
    if (trilha.size() > 120) trilha.resize(120);
    if (!tr.formacao) return;
    int i = 0;
    for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All"))) {
        Obj* c = vivo(b) ? ler<Obj*>(b, "combatant") : nullptr;
        Obj* ag = c ? ler<Obj*>(b, "agent") : nullptr;
        if (i >= 24) break;
        if (!vivo(c) || ler<float>(c, "Hp") <= 0 || !vivo(ag) || !valor<bool>(chamar(ag, "get_enabled"))) continue;
        V3 d;
        float a = relogio_troll * 1.5f + i * 6.2832f / 24;
        if (tr.formacao == 1) d = p + V3{cosf(a) * 6, 0, sinf(a) * 6};
        else if (tr.formacao == 2) {
            size_t n = (i + 1) * 4;
            if (n >= trilha.size()) break;
            d = trilha[n];
        } else if (tr.formacao == 3) d = p + f * (2.5f + i / 8 * 1.2f) + lado * ((i % 8 - 3.5f) * 0.9f);
        else d = p - f * (3 + i / 6 * 1.8f) + lado * ((i % 6 - 2.5f) * 1.8f);
        chamar(ag, "Warp", {&d});
        i++;
    }
}

void modo_caos() {
    static ULONGLONG prox = 0;
    ULONGLONG t = GetTickCount64();
    if (!tr.caos) { prox = t + 2000; return; }
    if (t < prox) return;
    prox = t + (ULONGLONG)(tr.caos_s * 1000);
    const Trolagem& x = trolagens[rand() % std::size(trolagens)];
    x.f();
    hud(std::string("CAOS: ") + x.nome);
}

// Em partida, a cada quadro.
void cuidar_trolagens() {
    relogio_troll += dt;
    modo_caos();
    formacao();

    static int forma = 0, minha = 0;
    static float maos = 1, pes = 1, cabeca = 1;
    static ULONGLONG prox = 0;
    bool hora = saindo || GetTickCount64() >= prox;
    if (hora) prox = GetTickCount64() + 500;
    if (tr.forma || forma)
        for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All"))) {
            Obj* c = vivo(b) ? ler<Obj*>(b, "combatant") : nullptr;
            Obj* corpo = c ? ler<Obj*>(b, "body") : nullptr;
            if (vivo(c) && corpo && ler<float>(c, "Hp") > 0) deformar(c, ler<Obj*>(corpo, "animator"), tr.forma, (float)((size_t)c / 64 % 97));
        }
    forma = tr.forma;
    Obj* hero = ler<Obj*>(jogador, "hero");
    Obj* meu = hero ? ler<Obj*>(hero, "animator") : nullptr;
    if (tr.minha_forma || minha) deformar(eu, meu, minha = tr.minha_forma, 0);
    if (hora) {
        if (tr.maos != 1 || maos != 1 || tr.pes != 1 || pes != 1)
            for (Obj* b : lista(ler_s<Obj*>("BotBrain", "All")))
                if (Obj* corpo = vivo(b) ? ler<Obj*>(b, "body") : nullptr) {
                    ossos(ler<Obj*>(corpo, "animator"), {17, 18}, tr.maos);
                    ossos(ler<Obj*>(corpo, "animator"), {5, 6}, tr.pes);
                }
        maos = tr.maos, pes = tr.pes;
        if (tr.minha_cabeca != 1 || cabeca != 1) ossos(meu, {10}, cabeca = tr.minha_cabeca);
    }

    escalar(pc, "gravity", tr.gravidade);
    escalar(pc, "fallGravity", tr.gravidade);
    if (!menu_aberto) {
        float* y = ref<float>(rig, "yaw");
        float* p = ref<float>(rig, "pitch");
        if (y && tr.beyblade) *y += 720 * dt;
        if (y && p && tr.bebado) {
            *y += sinf(relogio_troll * 1.7f) * 35 * dt;
            *p = std::clamp(*p + cosf(relogio_troll * 1.3f) * 14 * dt, -85.f, 75.f);
        }
        static float antes = 0;  // tremor: só a diferença entre deslocamentos, sem desviar a mira
        float novo = tr.tremor ? sorte(-1.2f, 1.2f) : 0;
        if (p) *p = std::clamp(*p + novo - antes, -85.f, 75.f);
        antes = novo;
    }
    static ULONGLONG prox_granada = 0;
    if (tr.chuva_granadas && GetTickCount64() >= prox_granada) {
        prox_granada = GetTickCount64() + 350;
        if (Obj* c = bot_sorteado()) granada(pos(c) + V3{sorte(-3, 3), 12, sorte(-3, 3)}, {0, -6, 0});
    }
    static int abates = 0;
    int k = ler<int>(eu, "Kills");
    if (tr.lento_no_abate && k > abates) lento_ate = GetTickCount64() + 900;
    abates = k;
}

// Sempre, inclusive no lobby.
void cuidar_ambiente() {
    balada();
    tom_dos_sons();
    static V3 g0;
    static float g = 1;
    if (tr.gravidade_mundo != g) {
        if (g == 1) g0 = valor<V3>(chamar_s("UnityEngine.Physics", "get_gravity"), {0, -9.81f, 0});
        g = tr.gravidade_mundo;
        V3 v = g0 * g;
        chamar_s("UnityEngine.Physics", "set_gravity", {&v});
    }
}

// Partida nova: os objetos antigos não existem mais.
void esquecer_trolagens() {
    for (auto& [c, k] : corpos) mono_gchandle_free(k.h);
    corpos.clear();
    for (auto& l : luzes_balada) mono_gchandle_free(l.h);
    luzes_balada.clear();
    depois.clear();
}
