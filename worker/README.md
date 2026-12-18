# オプションのIPv6 DDNS

自宅のIPv6プレフィックスが変わる場合に使います。AAAAを手動登録して運用する場合、この手順は不要です。WorkerとPico Wの組み合わせは実験段階です。実アカウントへのデプロイは自動では行いません。

Pico WがHTTPSでWorkerへPOSTし、Workerは [Cloudflareが付ける接続元IPv6](https://developers.cloudflare.com/fundamentals/reference/http-headers/#cf-connecting-ip) を、設定済みの1ホストにだけ登録します。WireGuardのパケットはWorkerを通りません。Pico Wに保存する更新用の鍵はWorker専用です。CloudflareのAPIトークンはWorkerだけが保持します。

1. Cloudflare Workersに `worker/index.mjs` をモジュール形式で登録し、HTTPSのホスト名を用意します。WireGuard接続先の名前とは別にしてください。
2. プロジェクトルートから `python3 tools/setup_ddns.py picow-ddns.example.workers.dev` を実際のWorker名で実行します。ペアリング後に行ってください。ローカルのCAストアからGTSとISRGの信頼済みルートを取り出し、TLSのホスト名・証明書・有効期間を検証するために使います。Workerの証明書チェーンが変わった場合はルートの確認と再ビルドが必要です。
3. Workerに次の値を設定します。秘密の値は [Workers Secrets](https://developers.cloudflare.com/workers/configuration/secrets/) で管理してください。

| 名前 | 設定 |
| --- | --- |
| `ZONE_ID` | 対象ゾーンのID |
| `RECORD_NAME` | 専用の完全なホスト名。例 `wake.example.com` |
| `UPDATE_KEY` | Secret。生成された `local/update.key` の中身。末尾の改行は除く |
| `CF_DNS_TOKEN` | Secret。対象ゾーンに限定した [DNS編集権限](https://developers.cloudflare.com/api/dns/records/methods/edit/) 付きのAPIトークン |

4. 名前が未使用なら初回更新時にAAAAを作ります。既存レコードを引き継ぐ場合は、その名前のレコードが対象のAAAA 1件だけであることを確認し、DNSのみにしてレコードのコメントを `picow-wireguard` に変更します。ほかの設定は競合扱いで更新を拒否します。
5. プロジェクトルートでビルドし、生成されたUF2をPico Wに書き込みます。

```sh
umask 077
cmake -S . -B build/pico-ddns -G Ninja -DCMAKE_BUILD_TYPE=Release -DENABLE_DDNS=ON
cmake --build build/pico-ddns
```

起動時、IPv6変更時、以後1時間ごとに確認します。失敗後は5分で再試行します。USBシリアルの `DDNS ready` とAAAAの値を確認してください。スマホが古い接続先を使い続けるときはトンネルをオフにしてから再接続します。
