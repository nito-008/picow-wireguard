# picow-wireguard

Raspberry Pi Pico W（RP2040）でスマホから1台のPCを起動する実験用ファームウェアです。Pico Wを常時給電し、起動したいPCは有線LANで同じブロードキャストドメインにつなぎます。

```text
スマホ ── IPv6 / WireGuard UDP 51820 ──▶ Pico W ── IPv4 / WoL UDP 9 ──▶ PC
      10.77.0.2                         10.77.0.1
```

スマホのトンネルをオンにし、ブラウザで **http://10.77.0.1/** を開いて「PCを起動」を押します。ページを開くだけでは送信しません。WoLアプリなら送信先に `10.77.0.1`、UDPポートに `9`、対象には設定済みの有線MACを指定します。

- 登録したスマホの鍵とトンネル内IPを使い、対象PCのMACを固定します。LANへのIP転送は無効です。
- WoLアプリは通常の102バイトのマジックパケットに対応します。重複送信は3秒間まとめます。
- ボタンの成功表示はLANへの送信結果です。PCの起動確認は別途必要です。
- スマホ側もIPv6接続が必要です。自宅側は2.4 GHz WPA2、IPv4 DHCP、IPv6 SLAAC、DNS、NTPが必要です。PC側のUEFIと有線NICでWoLを有効にしてください。
- ルーターのIPv6受信制限で外から届かない場合があります。設定できる場合はPico W宛てのUDP 51820だけを許可してください。HTTPやUDP 9の外部公開、ファイアウォールの全面無効化は不要です。

## 外部からの着信が制限される回線

自宅ルーターが外部発のUDPを遮断するときは、[スマホとPico Wの両方から接続を始める手順](rendezvous/README.md) を試せます。スマホの一時的なIPv6をCloudflare Worker経由でPico Wへ渡します。Workerはトンネルの通信を中継せず、PCを起動する権限も持ちません。専用の接続キーとPico W側の定期的なHTTPS通信が必要です。携帯回線やルーターの制限によってはこの方法でも接続できません。

## 初回ペアリングとビルド

Pico SDK 2.3.1で確認しています。Nixではプロジェクトのルートで以下を実行します。初回のCMake実行時に、固定した [wireguard-lwip](https://github.com/smartalock/wireguard-lwip/tree/cfba91666590e86bd67842c71cedf9a423be823a) を取得し、SHA-256を確認してIPv6用のパッチを適用します。

```sh
nix-shell
umask 077
python3 tools/pair.py
cmake -S . -B build/pico -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/pico
qrencode -s 8 -o local/phone.png < local/phone.conf
```

`pair.py` にはホスト名（例 `wake.example.com`）、PCの有線MAC、SSID、Wi-Fiパスフレーズを入力します。WireGuardの鍵は双方ともローカルで生成します。既存の設定は上書きしません。再ビルド時は同じ設定を使います。

**秘密情報の扱い**　`local/`、ビルド出力、バックアップ、QR画像には秘密鍵やWi-Fi設定が含まれます。Gitに追加したり、人に送ったりしないでください。ボード自体も秘密情報として管理してください。スマホを紛失したら鍵を作り直してPico Wにも書き直します。

## 書き込みと接続確認

1. BOOTSELを押しながらUSB接続し、必要なら先に `picotool save -a -v local/backup.uf2` で旧版を保存します。接続した対象を確認してから `picotool load -v -x build/pico/picow-wireguard.uf2` を実行します。RPI-RP2にUF2をコピーしても書き込めます。
2. Wi-Fi接続、時刻同期とグローバルIPv6の取得が終わるとLEDが点灯します。USBシリアルには30秒ごとに `IPv6=... clock=ready tunnel=ready` と表示されます。これは待受開始を示します。
3. DNSに専用ホスト名のAAAAレコードを1件作成します。値は **Pico WのIPv6** です。Cloudflareでは [DNSのみ](https://developers.cloudflare.com/dns/proxy-status/) にし、TTLを120秒程度に設定します。IPv6が変わったらAAAAを更新し、スマホのトンネルを一度オフにして再接続します。
4. スマホのWireGuardアプリで `local/phone.png` を読み取ります。DNS設定前に試す場合は、アプリで接続先を `[PicoのIPv6]:51820` に一時変更できます。トンネルを通るのは `10.77.0.1/32` のみです。
5. 自宅Wi-Fiで接続を確認し、次にWi-Fiを切って携帯回線から再確認します。ハンドシェイクが成立しない場合は、携帯回線のIPv6、AAAAの値、ルーターのIPv6受信設定を確認します。自宅内からの成功だけでは外部から届くか判定できません。
6. `http://10.77.0.1/` のボタンを押します。シリアルの `WoL packet sent` が出ても起動しない場合は、指定したMAC、PCの電源状態、NICの待機電力、Wi-Fiと有線LAN間のブロードキャスト制限を確認します。

### USBシリアルでの切り分け

5秒ごとに起動後の累積件数を表示します。トンネルをオフにして携帯回線に切り替え、オンに戻してからページを開き、直前との増分を見ます。

| 項目 | 示すもの |
| --- | --- |
| `udp` | Pico WのUDP 51820に到着したデータグラム。無関係なパケットも含む |
| `auth` | 登録鍵で認証されたハンドシェイク開始要求 |
| `inner` | 復号できたトンネル内IPパケット。キープアライブは含まない |
| `http` | 起動ページでヘッダー末尾まで受信したHTTPリクエスト |

`udp` が増えない場合、ブラウザの応答処理に届く手前で止まっています。`auth` だけが増えるときは応答の経路やスマホ側の接続状態を、`inner` が増えても `http` が増えないときはブラウザで指定したURLやHTTPS自動切り替えを確認してください。

### USBからの接続実験

対応するWireGuardクライアントのインターフェースをUDP 51821で待ち受けさせ、Pico WのUDP 51820に接続します。USBシリアルへ `DIAL 2001:db8::1` のように、クライアント自身の実際のグローバルIPv6を改行付きで一度送ると、Pico Wからも同じ鍵で接続を開始します。接続先や鍵は追加されません。`STATS` で件数を表示し、`STOP` または30秒後に試験を終了して通常待受へ戻ります。この操作は既存セッションを切断します。ネットワーク経由の操作には対応していません。

### オプションの自動更新

通常ビルドでは手動でAAAAを登録します。自動化する場合は [Workerの手順](worker/README.md) を参照してください。WireGuardの通信先はどちらもPico Wです。

## 開発用テスト

実機がなくてもテスト用の鍵でビルドできます。テスト用UF2は実機運用に使わないでください。

```sh
python3 tools/pair.py --demo
cmake -S . -B build/demo -G Ninja -DCONFIG_DIR="$PWD/build/demo-config" -DCMAKE_BUILD_TYPE=Release
cmake --build build/demo
cmake -S . -B build/host -G Ninja -DHOST_TEST=ON
cmake --build build/host
tests/integration.sh
python3 -m unittest discover -s tests
node tests/worker.mjs
```

Linuxのユーザー・ネットワーク名前空間、TUN、カーネル版WireGuardを使います。ホスト版lwIPへのIPv6ハンドシェイク、トンネル内のHTTP、WoLパケットの宛先・内容、対象違いと連打の処理を確認します。実LANへの送信はありません。WorkerのテストにはNode.js 22以降を使い、Cloudflare APIを模擬します。

暗号処理は上流ライブラリを使用しています。[ライセンス](cmake/wireguard-lwip.LICENSE) を参照してください。外部からの常時運用を含むセキュリティ監査は行っていません。
