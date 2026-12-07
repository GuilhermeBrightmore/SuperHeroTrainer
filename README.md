# Super Hero Trainer

Trainer em C++ para o Super Hero Royale (Unity Mono, D3D11), para partidas locais contra bots. É uma DLL com menu ImGui.

Se detectar o modo online do jogo, o trainer se bloqueia e desliga todas as funções.

## Baixar

Pegue a `SuperHeroTrainer.dll` na página de [Releases](../../releases/latest).

## Usar

1. Abra o jogo e espere o lobby.
2. Injete a DLL no `Prototype.exe` com um injetor de 64 bits.

| Tecla | Função |
|---|---|
| INSERT | Abre e fecha o menu |
| F4 | Lança você como foguete |
| F5 | Voar |
| F6 | ESP |
| F11 | Repete a última trollagem |
| END | Descarrega a DLL |

## Funções

- **Jogador:** vida infinita, voo, velocidade, pulo, jetpack, gel, kits e granadas infinitos, tamanho
- **Armas:** munição infinita, recarga, recuo, espalhamento, cadência, dano, pegar qualquer arma
- **Mira:** aimbot, tiro teleguiado, disparo automático
- **ESP:** caixa, vida, nome, arma, distância, itens e veículos
- **Bots:** congelar, cegar, trazer, lançar, eliminar, mudar o tamanho
- **TROLL:** vitória instantânea, tiros especiais, formas do corpo, formações, chuva de carros, modo caos
- **Heróis:** troca de personagem durante a partida
- **Mundo:** tempo, zona, campo de visão, itens, veículos

"+10.000 de ouro", "+50 abates" e as vitórias instantâneas alteram o perfil salvo. Faça uma cópia do save antes.

## Compilar

Precisa do Visual Studio 2022 com "Desenvolvimento para desktop com C++". Abra `SuperHeroTrainer.sln` e compile em **Release | x64**. A DLL sai em `build/SuperHeroTrainer.dll`.

## Bibliotecas

[Dear ImGui](https://github.com/ocornut/imgui) (MIT) e [MinHook](https://github.com/TsudaKageyu/minhook) (BSD 2-Clause), em `externo/` com as licenças.
