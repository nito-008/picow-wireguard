# 携帯回線からPico Wに直接接続する

外部からのIPv6着信が制限されている環境向けの実験機能です。スマホとPico Wの双方からWireGuardの通信を始めます。Cloudflare Workerは2台の接続先を合わせるための連絡に使います。WorkerからLANにアクセスする機能はありません。

## 使い方

1. スマホのWireGuardで `local/mobile.png` を読み込み、登録したトンネルをオンにします。すでに同じ鍵のプロファイルがある場合は、インターフェースの待受ポートを `51821` に変更しても構いません。Pico Wの接続先は `ホスト名:51820` のままです。同じ鍵を複数の端末で同時に使わないでください。
2. スマホの標準カメラで `local/connect.png` を読み込み、普段使うブラウザで開きます。「Pico W に接続」を押します。初回はブラウザに専用キーを保存します。ブックマークする場合は同じブラウザとプロファイルで開いてください。
3. Pico Wが接続先を受け取るとリンクが表示されます。「起動ページを開く」から `http://10.77.0.1/` に進みます。ここが表示されて初めてWireGuard経由の通信が確認できます。
4. 「PCを起動」を押すと1台のPCに起動信号を送信します。すでにトンネルが使えるときは直接このページを開けます。

QR画像は両方とも秘密情報です。Worker用のURLの `#` 以降に接続キーが含まれます。ブラウザでページを開くとURLから取り除かれます。ブラウザのデータを消した場合は再度QRを読み込んでください。

## 接続の仕組みと制限

- スマホはブラウザのHTTPS通信で接続をリクエストします。Workerは [Cloudflareが認識した接続元IPv6](https://developers.cloudflare.com/fundamentals/reference/http-headers/#cf-connecting-ip) を使います。リクエスト本文から送信先を指定することはできません。
- WorkerはDurable Objectに最新のリクエスト1件だけを入れます。有効期間は45秒で、受け取り時にアドレスを消します。期限切れのデータは読み出せず、アラームで削除します。Workerの認証キーはスマホ用とPico W用で異なります。
- Pico Wは認証付きHTTPSで接続先を取得し、登録済みの相手にUDP 51821で接続を開始します。30秒以内に成立しない場合は通常待受へ戻ります。接続が成立すれば、以降のWireGuard通信は当事者間で行います。
- ブラウザとWireGuardの送信元IPv6が異なると接続できないことがあります。IPv4のみの回線、プロキシやプライベートリレー、UDPの受信制限は主な確認箇所です。モバイル回線を変えたときは再度接続をリクエストしてください。
- DNSに登録するのはPico WのグローバルIPv6です。手動のAAAA管理が前提です。`ENABLE_DDNS` とは併用できません。
- ローカルのシリアル出力で `Worker ready`、`WG dial started`、`WireGuard peer connected` の順に確認できます。Workerに問い合わせる間隔は10秒にHTTPS処理時間が加わります。Cloudflareアカウント全体の利用量は [Durable Objectsの料金と制限](https://developers.cloudflare.com/durable-objects/platform/pricing/) を参照してください。

## 初回構築

ルートのREADMEに従ってペアリングを済ませ、以下をリポジトリのルートから実行します。新規プロジェクトでは自分のアカウントで未使用のWorker名を選びます。既存のWorker名を指定するとデプロイが上書きされます。

```sh
nix-shell
umask 077
python3 tools/setup_connect.py
npm install --prefix build/cloud --no-audit --no-fund wrangler@4.176.0
export PATH="$PWD/build/cloud/node_modules/.bin:$PATH"
wrangler login --scopes account:read user:read workers_scripts:write
wrangler deploy -c rendezvous/wrangler.toml --name YOUR-WORKER --secrets-file "$PWD/local/worker.json"
```

表示されたWorkerホスト名を指定します。次は例です。

```sh
python3 tools/setup_connect.py your-worker.example.workers.dev
cmake -S . -B build/connect -G Ninja -DENABLE_CONNECT=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/connect
picotool load -v -x build/connect/picow-wireguard.uf2
```

`local/worker.json` の内容をGitやチャットに貼らないでください。漏れたときは両方のWorkerキーを更新し、Worker、ファームウェア、スマホ用QRを再生成します。WireGuard鍵を紛失したときはペアリングもやり直してください。

## ローカルテスト

```sh
wrangler deploy -c rendezvous/wrangler.toml --dry-run --outdir "$PWD/build/worker"
npm install --prefix build/miniflare --no-audit --no-fund miniflare@4.20260730.0
NODE_PATH="$PWD/build/miniflare/node_modules" node tests/rendezvous.cjs
```
