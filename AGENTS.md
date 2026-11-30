# Regras de codigo LoRa

## Estrutura

- A pasta `Core/` pertence ao STM32CubeMX. Mantem alteracoes manuais aos
  ficheiros gerados dentro dos blocos `USER CODE`.
- Guarda o codigo proprio em `App/`, ao lado de `Core/`. Coloca o ficheiro
  `.c` e o seu `.h` na mesma pasta, com o mesmo nome de base.
- `App/drivers/` liga a aplicacao a biblioteca STM32 LL. `App/protocol/`
  guarda protocolos independentes dos perifericos, como o parser AT.
- Usa o mesmo caminho para o grupo Keil e a pasta no disco. Por exemplo,
  o grupo `App/task/at_control` corresponde a pasta `App/task/at_control`.
  Atualiza os caminhos nos projetos Keil e no VS Code ao mover um modulo.
- Mantem a estrutura dos modulos de aplicacao nas duas copias do firmware.
  Os testes podem existir apenas na copia principal.

## Nomes e comunicacao

- Nomeia as tasks pela funcao. Usa a mesma base na pasta, nos ficheiros e
  nos simbolos C. Usa maiusculas no nome RTX e minusculas nos nomes C e nas
  pastas. Exemplo: `AT_CONTROL` e `at_control.c` / `at_control.h`.
- Usa nomes UART, USART e SPI nas interfaces de drivers e na configuracao
  dos perifericos. Os nomes das tasks indicam a funcao e, quando aplicavel,
  a banda.
- Sinaliza fim de TX e RX por interrupcao. A espera da task deve usar
  eventos RTX com timeout. Protege a rececao UART por DMA com interrupcoes
  de meio e fim do buffer e descarta tramas afetadas por overflow.

## Builds e verificacao

- `LoRa.uvprojx` e a referencia para grupos, fontes e pastas de saida.
  O script de build compila o target selecionado sem reescrever o projeto.
- SIL executa o protocolo real no simulador, com stubs para os drivers.
  PIL e HIL correm no MCU real. O HIL usa os drivers STM32 LL e testa
  tambem o percurso AT pela UART fisica.
- Os cinco targets chamam `tools/pre-build.bat` antes de compilar e
  `tools/post-build.bat` depois. Estas verificacoes correm tanto no Keil como
  nas tarefas do VS Code. As diferencas de estrutura e referencias em falta
  fazem falhar o build. O pos-build do SIL executa tambem o Unicorn.
- Depois de mover ficheiros, executa `python tools/find_unused.py --app-only`
  na pasta `sw` e confirma que a estrutura do Keil coincide com a do disco.
  Compila os targets afetados e corre o SIL.

