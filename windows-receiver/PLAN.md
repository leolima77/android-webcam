# Receptor Windows

O Xiaomi funciona como webcam de sistema por USB, com um receptor C++ e Media Foundation. O mesmo protocolo WCM1 do Android atende às duas versões do Windows.

| Alvo inicial | Registro da câmera | Pré-requisito de implantação |
|---|---|---|
| Windows 10 22H2 x64, build 19045 | Camera Frame Server Custom Media Source com dispositivo PnP próprio, stub UMDF e INF que associa a interface de câmera à CLSID da fonte | Pacote de driver assinado e instalação com privilégios administrativos |
| Windows 11 x64, build 22000 ou superior | `MFCreateVirtualCamera` com fonte de software, duração de sistema e acesso para todos os usuários | Registro de máquina da fonte COM e instalação com privilégios administrativos |

A build 19045 e x64 são o recorte inicial de validação. O suporte a Windows 10 anteriores e a outras arquiteturas depende de validação própria. O caminho Windows 11 mantém o registro previsto no handoff. OBS pode ser usado como cliente de teste.

## Arquitetura

```text
Android -> adb forward -> WCM1/TCP -> decodificador H.264 Media Foundation
                                            |-> prévia Win32
                                            +-> fonte COM -> Camera Frame Server -> aplicativos
```

O receptor e a fonte COM compartilham o código de transporte e decodificação. A DLL oferece `IMFMediaSource`, `IMFMediaSourceEx`, `IMFMediaStream`, eventos e `IKsControl`, conforme o contrato do Frame Server. Os binários comuns precisam carregar na build 19045. A chamada exclusiva do Windows 11 fica no utilitário de registro dessa versão.

O Android permite um cliente TCP por vez. Durante o uso da webcam, a fonte COM tem a conexão e a prévia deve usar a câmera registrada se for aberta simultaneamente. A DLL roda no Frame Server, em Session 0 como Local Service. O adb e a interação com o usuário ficam fora da DLL. Validar o loopback a partir da sessão do serviço com o encaminhamento feito pelo adb.

Começar a câmera de laboratório com um formato NV12 fixo. A fonte precisa anunciar formatos mesmo com o celular desconectado. Depois, manter o formato negociado pelo aplicativo ao trocar resolução ou fps no Android. Testar conversão e cadência de saída antes de prometer 4K ou oferecer YUY2 para clientes que precisarem dele.

## Fases e critérios

0. **Ambiente.** Confirmar build, arquitetura, espaço, adb, dispositivo USB, encaminhamento e handshake `WCM1`, MSVC e SDK. O WDK é necessário para o protótipo do Windows 10. Aplicar as regras de instalação e a pausa para reporte do handoff.
1. **Receptor comum.** Compilar e testar primeiro com fonte H.264 sintética e depois com o Xiaomi. Verificar resolução, fps, desconexão e mudanças de formato com a prévia.
2. **Viabilidade da fonte COM.** Usar o [SimpleMediaSource](https://learn.microsoft.com/en-us/samples/microsoft/windows-driver-samples/simplemediasource-sample/) como referência e provar enumeração, abertura e captura sintética na build 19045. O [INF do repositório](https://raw.githubusercontent.com/microsoft/Windows-driver-samples/main/general/SimpleMediaSource/SimpleMediaSourceDriver/SimpleMediaSourceDriver.inf) declara mínimo 17134. O INF publicado no [artigo do Frame Server](https://learn.microsoft.com/en-us/windows-hardware/drivers/stream/frame-server-custom-media-source) declara mínimo 25326. Usar o primeiro como referência e conferir as versões e as ferramentas de instalação no host. Qualquer decisão de assinatura deve ser autorizada antes da implantação.
3. **Câmera com vídeo Android.** Integrar a mesma fonte com o PnP/UMDF no Windows 10 e com `MFCreateVirtualCamera` no Windows 11. Confirmar ativação da CLSID pelo serviço e registrar o método observado em cada versão. Validar app Câmera, navegador, Teams e Zoom nas duas versões, inclusive imagem recebida pelo outro participante de uma chamada. Testar inicialização sem celular, reconexão, suspensão e remoção.
4. **Instalação e distribuição.** Criar `install.ps1` e `uninstall.ps1` com elevação e rollback. No Windows 10, registrar e remover somente o dispositivo, o pacote e os componentes do produto. No Windows 11, registrar a DLL e criar/remover a câmera pela API. Planejar HLK/WHCP para o pacote de distribuição do Windows 10 e confirmar a submissão aplicável antes de contar com a distribuição pública.

Referências de implantação: [WDK para Visual Studio 2022](https://learn.microsoft.com/en-us/windows-hardware/drivers/other-wdk-downloads), [API de câmera virtual](https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera), [opções de assinatura](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings) e [WHCP para Windows 10 22H2](https://techcommunity.microsoft.com/blog/windows-hardware-certification/whcp-guidance-for-windows-10-version-22h2/3586362).
