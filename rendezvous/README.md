# 携帯回線からPico Wに直接接続する

外部からのIPv6着信が制限されている環境向けの接続方法です。スマホとPico Wの双方からWireGuardの通信を始めます。Cloudflare Workerは2台の接続先を合わせるための連絡に使います。WorkerからLANにアクセスする機能はありません。

## 使い方

1. スマホのWireGuardで `local/mobile.png` を読み込み、登録したトンネルをオンにします。すでに同じ鍵のプロファイルがある場合は、インターフェースの待受ポートを `51821` に変更しても構いません。Pico Wの接続先は `ホスト名:51820` のままです。同じ鍵を複数の端末で同時に使わないでください。
2. スマホの標準カメラで `local/connect.png` を読み込み、普段使うブラウザで開きます。「Pico W に接続」を押します。初回はブラウザに専用キーを保存します。ブックマークする場合は同じブラウザとプロファイルで開いてください。
3. Pico Wが接続先を受け取るとリンクが表示されます。「起動ページを開く」から `http://10.77.0.1/` に進みます。ここが表示されて初めてWireGuard経由の通信が確認できます。
4. 「PCを起動」を押すと1台のPCに起動信号を送信します。すでにトンネルが使えるときは直接このページを開けます。

QR画像は両方とも秘密情報です。Worker用のURLの `#` 以降に接続キーが含まれます。ブラウザでページを開くとURLから取り除かれます。ブラウザのデータを消した場合は再度QRを読み込んでください。

## 接続の仕組みと制限

- スマホはブラウザのHTTPS通信で接続をリクエストします。Workerは [Cloudflareが認識した接続元IPv6](https://developers.cloudflare.com/fundamentals/reference/http-headers/#cf-connecting-ip) を使います。リクエスト本文から送信先を指定することはできません。
- WorkerはDurable Objectに最新のリクエスト1件だけを入れます。有効期間は45秒で、受け取り時にアドレスを消します。期限切れのデータは読み出せず、アラームで削除します。Workerの認証キーはスマホ用とPico W用で異なります。
- Pico Wは起動後に認証付きWebSocket（WSS、TCP 443、`/ws`）を開きます。Workerから接続先が届くと、登録済みの相手にUDP 51821で接続を開始します。30秒以内に成立しない場合は通常待受へ戻ります。接続が成立すれば、以降のWireGuard通信は当事者間で行います。
- ブラウザとWireGuardの送信元IPv6が異なると接続できないことがあります。IPv4のみの回線、プロキシやプライベートリレー、UDPの受信制限は主な確認箇所です。モバイル回線を変えたときは再度接続をリクエストしてください。
- DNSに登録するのはPico WのグローバルIPv6です。手動のAAAA管理が前提です。`ENABLE_DDNS` とは併用できません。
- Pico Wは25秒ごとに生存確認を送り、10秒以内に応答がない場合は再接続します。再試行間隔は2秒から最大30秒です。Workerは未確認のリクエストが有効な間、再接続時に再送します。旧ファーム用の `/poll` はWebSocket接続中は受け取りできません。
- ローカルのシリアル出力で `Worker WebSocket connected`、`WG dial started`、`WireGuard peer connected` の順に確認できます。Cloudflareアカウント全体の利用量は [Durable Objectsの料金と制限](https://developers.cloudflare.com/durable-objects/platform/pricing/) を参照してください。

## 初回構築

ルートのREADMEに従ってペアリングを済ませ、以下をリポジトリのルートから実行します。新規プロジェクトでは自分のアカウントで未使用のWorker名を選びます。既存のWorker名を指定するとデプロイが上書きされます。デフォルトでは `workers.dev` を無効にしています。独自ドメインを使う場合は下の手順で設定してください。`workers.dev` を使う場合はデプロイ前に `rendezvous/wrangler.toml` の `workers_dev` を `true` に変更します。

```sh
nix-shell
umask 077
python3 tools/setup_connect.py
# Wranglerが導入済みなら次の2行は省略できます。
npm install --prefix build/cloud --no-audit --no-fund wrangler@4.176.0
export PATH="$PWD/build/cloud/node_modules/.bin:$PATH"
# 初回または再認証が必要なときだけログインします。
wrangler login --scopes account:read user:read workers_scripts:write
wrangler deploy -c rendezvous/wrangler.toml --secrets-file "$PWD/local/worker.json"
```

次は `workers.dev` を使う場合の例です。独自ドメインを使う場合は、先に下の手順でホスト名を設定してください。

```sh
python3 tools/setup_connect.py picow-wireguard-rendezvous.example.workers.dev
cmake -S . -B build/connect -G Ninja -DENABLE_CONNECT=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/connect
picotool load -v -x build/connect/picow-wireguard.uf2
```

`local/worker.json` の内容をGitやチャットに貼らないでください。漏れたときは両方のWorkerキーを更新し、Worker、ファームウェア、スマホ用QRを再生成します。WireGuard鍵を紛失したときはペアリングもやり直してください。

## 独自ドメインで運用する場合

WireGuard用とWorker用に異なる名前を用意します。例えば `pico.wake.example.com` はPico WのIPv6を指すDNSのみのAAAA、`wake.example.com` はWorkerのカスタムドメインとして使います。スマホのWireGuard接続先には前者とポート51820を設定します。

[Cloudflareのカスタムドメイン](https://developers.cloudflare.com/workers/configuration/routing/custom-domains/)を対象Workerに割り当て、HTTPSで正しいページが表示されることを確認してください。初回構築時は `python3 tools/setup_connect.py --custom-domain wake.example.com` でファームウェア用設定とQRを生成します。移行時は以前の設定をバックアップし、同じWorkerであることを確認してから古い `local/connect.h` を退避してください。接続ページのドメインが変わると、スマホのブラウザで新しい `connect.png` を再度読み込む必要があります。

Pico Wの再ビルド・書き込みとHTTPS疎通確認後に、必要に応じて `workers.dev` を無効化します。再デプロイ時に元に戻らないよう、運用用のWrangler設定では `workers_dev = false` を指定してください。

## ローカルテスト

```sh
cc -Isrc tests/websocket.c src/websocket.c -o build/test-ws && build/test-ws
wrangler deploy -c rendezvous/wrangler.toml --dry-run --outdir "$PWD/build/worker"
npm install --prefix build/miniflare --no-audit --no-fund miniflare@4.20260730.0
NODE_PATH="$PWD/build/miniflare/node_modules" node tests/rendezvous.cjs
```
