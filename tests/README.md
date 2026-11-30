# Testes LoRa SIL e PIL

- **SIL (Software-in-the-Loop).** O código corre no PC, com o processador ARM emulado
  no Unicorn e com SPI, UART e eventos RTX simulados. A tarefa executa os testes e
  apresenta o resultado.
- **PIL (Processor-in-the-Loop).** O firmware corre no STM32G0B1 da placa, com os
  periféricos, os drivers e as interrupções reais. A tarefa do VS Code compila o
  firmware. Os resultados são obtidos após gravar e executar o firmware na placa.

No Keil µVision, abre `MDK-ARM/LoRa.uvprojx` e escolhe **Debug**, **Release**,
**PIL** ou **SIL** no seletor de targets. **Build** no target SIL compila o AXF
e corre automaticamente os testes no Unicorn (e **Debug / Ctrl+F5** corre no
simulador Cortex-M0+ do Keil com `tests/sil_keil.ini`). **Build** no target PIL
gera o firmware que se grava na placa.

- **Debug.** Firmware de produção com símbolos e asserts ativos. O build gera
  `MDK-ARM/LoRa_Debug/LoRa_Debug.hex` e o AXF para o debugger.
- **Release.** Firmware de produção com otimização de tamanho, `NDEBUG` e sem
  símbolos de debug. O build gera `MDK-ARM/LoRa_Release/LoRa_Release.hex`.

Abre a pasta `C:\Users\pc\lora\sw` no VS Code. Instala as extensoes recomendadas
na vista **Extensions**. Usa **Terminal > Run Task** para escolher uma tarefa LoRa.

- **LoRa SIL: instalar dependencias** coloca Unicorn e pyelftools na pasta `tests/.python`. Requer Python
  3 com pip. O script aceita tambem o Python incluido no KiCad 10.
- **LoRa SIL: compilar, testar e medir cobertura** compila o C para ARM Thumb e executa-o no
  Unicorn com o modelo Cortex-M0 (ARMv6-M). Usa o parser AT do firmware com UART simulada e
  stubs SPI. Cobre comandos, linhas invalidas, descarte e recuperacao,
  eventos de conclusão SPI e propagação de `IO_TIMEOUT`. O worker real corre com stubs dos
  drivers e dos eventos RTX, e testa IRQs em ordem alternada, timeout com evento
  em falta, erro e recuperacao. A imagem fica em `MDK-ARM/LoRa_SIL/LoRa_SIL.axf`.
- **LoRa PIL: compilar testes para o MCU** compila o target PIL do projeto
  `MDK-ARM/LoRa.uvprojx`. O AXF e o HEX ficam em `MDK-ARM/LoRa_PIL/`.

Os scripts usam Windows PowerShell, Keil MDK com Arm Compiler 6 e os
packs ARM CMSIS 6.4.0 e CMSIS-RTX 5.9.0 nos caminhos usados pelo projeto atual.
O script `tools/build-firmware.ps1` compila qualquer target do projeto existente em `MDK-ARM/LoRa.uvprojx`. Usa os grupos e as pastas de saída definidos no próprio projeto. Para builds isolados, continuam disponíveis `run-sil.ps1` e `build-pil.ps1`.

## Executar PIL no hardware

Com a placa desligada, liga TX PC6 a RX PC7 (LPUART2), com niveis de 3,3 V. Se
usares um adaptador serial para ler o log, liga a entrada RX do adaptador a PC6
e liga GND. Usa 115200, 8N1. Para testar overflow DMA liga tambem PA2 a PA3 (USART2). As duas radios
precisam de estar montadas.

Grava apenas `LoRa_PIL.hex` na placa de testes. O firmware corre
automaticamente e imprime o resultado dos doze casos. Tambem podes ver
`lora_hw_results` no debugger com o AXF. `verdict` vale 1 para PASS, 2 para FAIL
e 0 para um caso que ficou por executar.

| Indice | Caso |
| --- | --- |
| 0 | Loopback UART |
| 1 | Timeout de TX com IRQ temporariamente mascarada |
| 2 | Timeout de RX sem dados |
| 3 | Loopback UART apos o timeout |
| 4, 5, 6 | Radio 433: resposta, timeout SPI/DMA, recuperacao |
| 7, 8, 9 | Radio 868: resposta, timeout SPI/DMA, recuperacao |
| 10, 11 | USART2: trama maior que o anel DMA e recuperacao |

O limite dos casos forcados e de 30 ticks RTX (30 ms com a configuracao atual),
com tolerancia de escalonamento. Os timeouts SPI usam o driver real e retiram
temporariamente a notificacao DMA. Os testes de resposta SPI leem o estado
do chip; nao emitem pacotes de radio.

## Estrutura do código

`Core/Inc` e `Core/Src` guardam os ficheiros gerados pelo CubeMX. Os módulos
próprios e os testes C estão em `App`, ao lado de `Core`, com cada par `.c` e `.h` na mesma
pasta. Os nomes dos grupos `App/...` do Keil seguem os caminhos no disco.

`python tools/find_unused.py --app-only` confirma a estrutura de cada target,
compara a árvore da aplicação nas duas cópias e devolve código de saída 1 ao
detetar diferenças. Os testes SIL e PIL existem na cópia principal.

## Compilar Debug e Release no VS Code

Usa **Ctrl+Shift+B** para o build Debug. Para Release, escolhe **Terminal →
Run Task → LoRa Release: compilar firmware**. Ambos compilam o target do
`MDK-ARM/LoRa.uvprojx` e executam os hooks pré-build e pós-build do Keil.

## Testing no VS Code

Abre a pasta `sw` no VS Code. Em **Testing**, seleciona **SIL — Keil + Unicorn**.
Usa **Run Test** para executar o SIL ou **Run Test with Coverage** para abrir
o resultado e a cobertura no próprio separador. Os dois botões usam a mesma
tarefa do Keil e os seus hooks de pré-build e pós-build.

A extensão local chama-se **LoRa SIL Testing**. Para instalar noutra máquina,
usa **Extensions: Install from VSIX** e seleciona
`.vscode/vscode-testing/lora-sil-testing-0.1.0.vsix`.

## Cobertura SIL no VS Code

Abre a pasta `sw` e corre **Tasks: Run Test Task**. A tarefa SIL chama o Keil
para compilar o AXF. O pós-build executa o AXF no Unicorn, associa os endereços
executados às linhas do DWARF e grava `MDK-ARM/LoRa_SIL/lcov.info`.

Com a extensão **Coverage Gutters**, as linhas cobertas aparecem ao abrir
um ficheiro da aplicação. Podes ativar manualmente com **Coverage Gutters: Watch**.
O terminal mostra a cobertura total e por ficheiro. A percentagem refere-se
às linhas da aplicação presentes no AXF SIL.

## Testes HIL em pytest (Dongle, MeshCore e Meshtastic)

A pasta `tests/hil/` contém a suite `pytest` preparada para comunicar com o dongle LoRa
Dual-Band pelas portas série USB (`USART1` AT control, `USART2` dados 433 MHz, `USART3`
dados 868 MHz e `USART5` mesh, todas a `115200 8N1` com controlo de fluxo `RTS/CTS`) e
configurar/validar os perfis **MeshCore** (`869.618 MHz SF8 BW=62.5 kHz CR=4/8 SYNC=0x1424`)
e **Meshtastic** (`869.525 MHz` / `433.875 MHz SF11 BW=250 kHz CR=4/5 SYNC=0x24B4`).

Sem placa ligada, os testes dos codecs MeshCore/Meshtastic correm normalmente e os testes de
hardware ficam `SKIPPED` automaticamente.

- **Executar com dongle ligado (auto-deteta `CTRL` por `AT+VER` e canais irmãos FT4232H):**
  `powershell -ExecutionPolicy Bypass -File tests/run-hil.ps1 -AutoPort`
- **Executar com portas explícitas, TX ativo (com antenas ligadas) e escuta real (10 s):**
  `powershell -ExecutionPolicy Bypass -File tests/run-hil.ps1 -CtrlPort COM5 -Data433Port COM6 -Data868Port COM7 -MeshPort COM8 -TxEnable -AirListenSeconds 10`
- **Filtrar por protocolo:** acrescenta `-m meshcore` ou `-m meshtastic` no fim do comando.



