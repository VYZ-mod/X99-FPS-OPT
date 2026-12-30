# Relatório Visual — GUI Moderna, Tipografia e Internacionalização (i18n)

## 1. Identidade visual (`X99FPSOPT.cpp`)
Inspirada na estética tecnológica limpa de fundo branco + acento vermelho carmesim + tipografia escura:
- **Canvas principal**: `#F8FAFC` (branco alabastro) com faixa superior carmesim de 5 px (`#C8102E`).
- **Cartões de conteúdo**: `#FFFFFF` com borda sutil `#E2E8F0` e barra lateral carmesim no cartão de hardware.
- **Botões owner-drawn (`BS_OWNERDRAW` / `WM_DRAWITEM`)**:
  - Primário (`ATIVAR / F1`): carmesim `#C8102E` com texto branco; muda para verde `#15803D` quando ativo (`RESTAURAR / F2`).
  - Secundários (`TREINAR`, `SALVAR BIN`): fundo `#FFFFFF`, borda `#CBD5E1`, texto `#0F172A`.
- **Barra de progresso**: trilha clara `#E2E8F0`, preenchimento `#C8102E` (`#16A34A` concluído, `#B91C1C` erro) e contraste dinâmico no rótulo central.
- **Badge de idioma**: exibe discretamente `PT-BR`, `EN-US`, `ES-ES` ou `ZH-CN` no topo direito.

## 2. Tipografia tecnológica selecionada
- **Idiomas latinos (`pt-BR`, `en-US`, `es-ES`)**: **`Bahnschrift`** (fonte geométrica inspirada em DIN, pré-instalada no Windows 10/11, alta legibilidade técnica sem dependências externas).
- **Chinês simplificado (`zh-CN`)**: **`Microsoft YaHei UI`** selecionada automaticamente via `preferredFontFace(lang)` para renderização nítida de glifos CJK sem caracteres ausentes.

## 3. Sistema automático de internacionalização (`next/core/shadercpu_i18n.hpp`)
- Detecta automaticamente o idioma de interface do Windows na inicialização via `GetUserDefaultUILanguage()`.
- Idiomas suportados:
  1. Português do Brasil (`pt-BR`, `0x0416`)
  2. Inglês (`en-US`, `0x0409` — padrão para qualquer idioma não suportado)
  3. Espanhol (`es-ES`, `0x040A` / `0x0C0A`)
  4. Chinês simplificado (`zh-CN`, `0x0804`)
- Todas as strings (título, subtítulo, botões, checkboxes, combo, progresso, banners, status, dicas de Admin, rótulos de CPU, OSD e logs) ficam centralizadas em `shadercpu::i18n::Strings`, separadas da lógica funcional e sem mistura de idiomas na mesma tela.
