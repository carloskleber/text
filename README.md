# TextASAP - leitor de texto, as simple as possible

Programa para Windows que só lê arquivos de texto, com foco em logs e CSV. Abre arquivos de vários GB, recarrega sozinho quando o arquivo muda e nunca grava nele. É um único `.exe`, sem instalador, sem runtime e sem permissão de administrador.

## Uso

Execute `text.exe arquivo.log`, arraste o arquivo para a janela ou use `Ctrl+O`. Cada janela mostra um arquivo; abrir outro cria outra janela.

- **Recarga automática:** a posição de leitura é mantida. Se a tela estiver no fim do arquivo, ela acompanha o crescimento. `F5` força a releitura.
- **Arquivos grandes:** a primeira tela aparece logo; a contagem de linhas continua enquanto você lê, com o andamento na barra de status.
- **Cores:** em logs, data, nível, origem, números e textos entre aspas, com fundo nas linhas de erro e aviso; em CSV, uma cor por coluna, com o separador detectado. O modo sai da extensão e das primeiras linhas, ou do menu **Cores**.
- **Busca:** percorre o arquivo inteiro sem travar a janela e continua da outra ponta. `Esc` cancela.
- **Copiar:** selecione com o mouse (`Shift+clique` estende, duplo clique pega a palavra), até 100 MB.
- **Codificação:** UTF-8, UTF-16 e Windows-1252, detectada ou escolhida no menu.

| Tecla | Ação |
|---|---|
| `↑` `↓` `PgUp` `PgDn` `Espaço` | rolar |
| `Ctrl+Home` / `Ctrl+End` | começo / fim do arquivo |
| `←` `→` `Home` `End`, `Shift+roda` | rolar na horizontal |
| `Ctrl+F`, `F3`, `Shift+F3` | localizar, próxima, anterior (na barra, `Enter` e `Shift+Enter`) |
| `Ctrl+G` | ir para linha |
| `Ctrl+A`, `Ctrl+C` | selecionar tudo, copiar |
| `Alt+Z` | quebra de linha |
| `Ctrl+roda`, `Ctrl++`, `Ctrl+-`, `Ctrl+0` | zoom |

As preferências ficam em `%APPDATA%\TextASAP\config.ini`.

## Como funciona

- O arquivo não é carregado: o programa lê blocos sob demanda e guarda a posição de uma a cada 1024 linhas.
- Linhas acima de 64 KB são exibidas em trechos; só o primeiro leva o número da linha.
- As cores são calculadas só para o que está na tela. Em CSV, as 200 linhas anteriores também são analisadas, porque um campo entre aspas pode atravessar linhas; um campo mais longo que isso pode sair com a cor errada.
- A busca compara os bytes do arquivo, sem convertê-lo. Ignora maiúsculas em letras latinas (com acento), gregas e cirílicas.
- A cada 0,5 s o programa confere tamanho, data e identidade do arquivo. Entre as leituras ele fica fechado, então quem grava pode renomeá-lo, substituí-lo ou apagá-lo.
- Até 64 MB, qualquer mudança refaz o índice. Acima disso, se o começo e o antigo fim não mudaram, só a parte nova é lida. Um arquivo grande que cresça e também seja alterado no meio pede `F5`.

## Compilar

No Windows, com Visual Studio 2022 ou mais novo (ou o Build Tools) e CMake:

```bash
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

O resultado é `build\Release\text.exe`. O build falha se ele passar de 300 KB.

Em outros sistemas, os mesmos comandos sem `-A x64` compilam e testam só o núcleo (`src/core/`, C++20 sem `windows.h`). A janela (`src/win/`) usa Win32 e GDI.

## Próximas versões

- **0.3:** cores para Fortran, C++, Java e Matlab.

## Licença

MIT. Ver [LICENSE](LICENSE).
