# Receptor para Windows: plano

Objetivo: o celular vira uma webcam no Windows, sem OBS e sem instalar driver de terceiros, com instalação de um passo.

## Escopo

- **Suportado:** Windows 11 (build 22000 ou superior). A câmera virtual usa `MFCreateVirtualCamera`, que exige essa versão.
- **Fora do escopo por enquanto:** Windows 10. Exigiria DirectShow, mais frágil. Decidir depois do primeiro release.
- **Linguagem:** C++ (COM e Media Foundation são APIs nativas).
- **Privilégio:** o usuário precisa de administrador na primeira instalação, para registrar a fonte COM. A instalação posterior é sem prompt, se possível.

## Arquitetura

```
celular (Camera2 + H.264)
   │  USB via adb forward, porta 9000, protocolo WCM1 (igual ao Mac)
   ▼
receptor (processo do usuário)
   │  recebe NALs, decodifica H.264 com o MFT do Media Foundation
   ▼
fonte de mídia COM (IMFMediaSource, DLL)  ◄── registrada como câmera
   │  entrega NV12 ao pipeline do sistema
   ▼
apps (navegador, Teams, Zoom) veem "Windows Virtual Camera"
```

Pontos de atenção que precisam de confirmação em máquina real:
1. A fonte COM roda dentro do serviço do sistema (Frame Server), não no processo do app. Isso define onde o estado e o socket ficam.
2. Se o registro da CLSID da fonte exige HKLM (administrador) ou pode ser HKCU.
3. Se a DLL precisa de assinatura digital para ser carregada. Testar com e sem assinatura.
4. Se a câmera virtual aparece como câmera comum em navegador, em Teams e em Zoom.

## Fases

1. **Decodificação (sem câmera virtual):** receptor em C++ que conecta no servidor, decodifica H.264 e mostra o vídeo numa janela. Valida protocolo e decoder.
2. **Fonte de mídia COM:** implementar `IMFMediaSource`/`IMFMediaStream` que entrega NV12 a partir dos quadros decodificados.
3. **Registro:** `MFCreateVirtualCamera` com lifetime de sistema, para a câmera persistir entre sessões.
4. **Instalador:** um `install.ps1` (ou MSI) que registra a DLL, cria a câmera e configura o adb. Desinstalação simétrica.
5. **Validação:** testar em Teams, Zoom, navegador e OBS (que também lê a câmera virtual).

## Mac

O receptor Mac continua como está. Para "plug and play" no Mac, a extensão nativa de câmera (CoreMediaIO) é o caminho certo, mas exige assinatura com entitlement de extensão de sistema. Isso depende de conta de desenvolvedor Apple e de espaço em disco (o disco tinha 496 MB livres na última checagem).

## Limitações conhecidas

- Não foi possível compilar nem testar código Windows neste Mac. Tudo que for escrito para Windows precisa de build e teste numa máquina Windows 11.
- O driver USB da Xiaomi precisa estar instalado no Windows.
- O adb precisa estar no PATH ou ser empacotado com o instalador.

## Pendências para começar a fase 1

- Acesso a uma máquina Windows 11 (ou confirmação de que o usuário roda os scripts de build e teste lá e reporta o resultado).
- Confirmação de que ferramentas de build podem ser instaladas (Visual Studio Build Tools ou MinGW). Visual Studio é grande e o espaço em disco do Mac não é relevante nesse caso, mas precisa ser avaliado na máquina Windows.
