[日本語](README.md) | [English](README_EN.md)

# Mini VST Host

Windows x64向けの軽量なスタンドアロンVSTホストです。VST2とVST3を読み込み、単体利用のSOLOモードと、複数プラグインを直列につなぐMULTIモードを備えています。

<p><img width="300" alt="Mini VST Host dark theme" src="assets/screenshots/mini-vst-host-multi-dark.png" /> <img width="300" alt="Mini VST Host light theme" src="assets/screenshots/mini-vst-host-multi-light.png" /></p>

MULTIモードで9つのVSTを並べた例です。Audio-BridgeとMediaPlayer VSTはMIXに設定しています。左がダークテーマ、右がライトテーマです。

## 主な機能

- SOLOではVSTを1つ読み込み、MULTIでは複数のVSTを上から順に処理
- 段の追加、ドラッグによる順序変更、スクロール、VSTごとの編集画面と出力ゲイン調整
- MULTIの各段をON、BYPASS、MIXに切り替え
- MIXはその段への入力音と処理音を加算して次の段へ渡します。自動音量調整は行いません
- 64bit VST2 DLLとVST3に対応。登録フォルダーをサブフォルダーまで検索
- WASAPIとオプションのASIO入出力。ASIO使用時も、追加のWASAPI出力へチェーン末尾の音を送れます
- ダーク／ライトテーマ、SOLO／MULTI別のウィンドウサイズ保存

MULTIの信号経路は入力から上段、下段の順で出力へ進みます。複雑な分岐や任意の並列配線はありません。削除ボタンは誤操作を防ぐため、最初のクリックで確認表示になり、同じボタンを2.5秒以内にもう一度押すと削除します。

## 対応環境と制限

- Windows x64
- VST2は64bit DLLのみ。32bit VST2、MIDI、テンポ同期には非対応
- VST3の主音声バスはモノラル／ステレオに対応。任意の多チャンネルルーティングには非対応
- VSTはホストと同じプロセス内で動作します。プラグイン自体の不具合でホストが終了する場合があります

## 保存

ホスト設定とホストが保持するVSTの状態は、実行ファイルと同じフォルダーにある `MiniVstHost.cfg` へまとめて保存します。ホスト設定をレジストリやAppDataへ書き込みません。ASIOドライバーの検出にはレジストリを読み取ります。第三者VSTの独自保存動作は、そのVSTの仕様に従います。実行ファイルのフォルダーには書き込み権限が必要です。

## ビルド

Visual Studio 2022 C++ツール、Windows SDK、CMake 3.25以降が必要です。初回のCMake構成時に固定リビジョンのVST3 SDKを取得するため、Gitとインターネット接続も必要です。ASIOは既定で無効です。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target mini_vst_host
ctest --test-dir build -C Release --output-on-failure
```

既存のVST3 SDKを使う場合は、構成時に `-DVST3SDK_ROOT="C:/SDK/vst3sdk"` を指定できます。SDKの固定リビジョンは `9fad9770f2ae8542ab1a548a68c1ad1ac690abe0` です。

ASIOを有効にする場合は、別途入手したライセンス条件に適合するASIO SDKを指定します。

```powershell
cmake -S . -B build-asio -G "Visual Studio 17 2022" -A x64 -DMINI_ENABLE_ASIO=ON -DASIO_SDK_ROOT="C:/SDK/ASIOSDK"
cmake --build build-asio --config Release --target mini_vst_host
```

## ライセンス

Mini VST Hostのオリジナル部分はGNU GPL version 3のみ（GPL-3.0-only）で公開します。全文は [LICENSE](LICENSE) を参照してください。第三者由来のコードとSDKの表記は [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) と各ライセンス文書に記載しています。VST、VST3、ASIOはSteinberg Media Technologies GmbHの商標です。VSTプラグインやASIOドライバーは同梱しません。
