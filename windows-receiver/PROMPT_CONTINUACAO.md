# Prompt para continuar a webcam Android no Windows

Você está continuando o desenvolvimento de uma webcam virtual para o projeto android-webcam. Trabalhe na branch `feat/windows-receiver`, cujo ponto de partida é o commit `e4006cf`. Leia `windows-receiver/PLAN.md`, `windows-receiver/PROMPT_WINDOWS.md` e `windows-receiver/README.md`. Use este prompt como registro mais recente do progresso.

## Objetivo

Fazer o vídeo do Xiaomi aparecer como webcam de sistema no Windows 10 22H2 x64 e no Windows 11 x64. No Windows 10, use Camera Frame Server com um dispositivo PnP e um stub UMDF. No Windows 11, use `MFCreateVirtualCamera`. Compartilhe o receptor H.264 e a fonte COM. Trabalhe em `windows-receiver`. Preserve o aplicativo Android, o receptor Mac e o protocolo existente.

## O que já foi entregue

- `receiver.cpp` e `receiver.hpp` recebem WCM1 pelo encaminhamento ADB local, processam H.264 Annex-B e entregam quadros NV12 via Media Foundation. `preview.cpp` mostra os quadros numa janela Win32. `build.cmd` compila e `replay.py` reproduz clipes de teste.
- No Windows 10 Pro 22H2 x64, build 19045.6466, o Xiaomi exibiu vídeo a 1600×720 e 30 fps. A prévia recuperou a conexão com uma fonte sintética. Os testes sintéticos confirmaram troca de resolução na mesma conexão e decodificação de 45 quadros a 3840×2160 e 30 fps. O Windows 11 ainda precisa ser validado.
- O exemplo oficial SimpleMediaSource foi compilado em Release x64 fora do repositório. A build limpa usou o MSBuild **amd64**, SDK 26100, WDK 10.1.26100.6584 com `OptionId.WDKVisualStudioDev17`, bibliotecas MSVC x64 Spectre e o submódulo WIL. Se precisar recriar o ambiente, baixe o exemplo com o submódulo ou extraia o WIL da revisão apontada pelo repositório oficial. O INF gerado usa UMDF 2.15.
- O catálogo do exemplo recebeu assinatura SHA-256 com um certificado local de teste. A tentativa de adicionar o pacote ao Driver Store no Boot Camp falhou com `0x800B0109` e `0xE0000247`. O log SetupAPI registrou raiz não confiável com Integridade de Código ativa. A rejeição ocorreu antes da criação da câmera. Nenhuma VM de teste foi encontrada naquele PC. O exemplo, as DLLs compiladas e o certificado ficam fora do Git.

## Retome a partir da Fase 2

1. Reproduza a prova sintética com SimpleMediaSource numa VM Windows 10 build 19045 preparada para drivers de teste, ou num host que aceite um pacote assinado de forma apropriada. Confirme enumeração como câmera, ativação pelo Frame Server e recebimento contínuo de quadros sintéticos por um cliente de captura. Registre versão do host, mídia negociada e resultados. Trate a validação de instalação como pendente enquanto houver apenas build ou teste local da DLL.
2. Implemente a fonte COM do produto em C++ com `IMFMediaSource`, `IMFMediaSourceEx`, `IMFMediaStream`, eventos e `IKsControl`, conforme o contrato do Frame Server. Comece com NV12 em formato fixo e quadros sintéticos. Reaproveite a interface NV12 de `receiver.hpp` para ligar o Xiaomi após validar o caminho sintético. Anuncie formatos com o celular desconectado e mantenha o formato que o cliente negociou durante uma troca de resolução ou fps no Android.
3. Isole o registro por versão. No Windows 10, empacote a fonte e o stub UMDF no dispositivo PnP. No Windows 11, use uma fonte de software com duração de sistema e acesso para todos os usuários. Confirme ativação da fonte pelo serviço e acesso ao encaminhamento ADB a partir da sessão do serviço. O Android permite um cliente TCP por vez, então uma prévia simultânea precisa consumir a câmera registrada.
4. Valide o app Câmera, navegador, Teams e Zoom nas duas versões, incluindo vídeo recebido pelo outro participante de uma chamada. Teste desconexão, reconexão, suspensão e remoção. Crie instalação e desinstalação com rollback conforme o plano. Registre separadamente a viabilidade em laboratório e os requisitos de assinatura para distribuição do pacote Windows 10.

## Como trabalhar

- Prossiga com implementação, compilação e verificações independentes quando uma etapa externa estiver bloqueada. Reaproveite o que está pronto e evite pedir nova autorização para ações já cobertas.
- Peça autorização antes de assinar novos binários, instalar drivers ou modificar o armazenamento de certificados, a configuração de inicialização ou as proteções do sistema. Use o ambiente de laboratório para a assinatura de teste. Se o Windows rejeitar o pacote, preserve os erros relevantes de PnPUtil e SetupAPI e identifique a etapa que falhou.
- Ao encerrar uma fase, informe quais arquivos mudaram, os comandos e resultados dos testes e os critérios ainda pendentes. Faça commit ou push somente se o usuário pedir. Mantenha certificados, chaves, binários e logs locais fora do repositório.

Referências oficiais já reunidas no plano e no [exemplo SimpleMediaSource](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/simplemediasource-sample/).
