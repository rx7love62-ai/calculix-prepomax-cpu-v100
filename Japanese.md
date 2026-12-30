# Windows 版の導入

[ZIP をダウンロード](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-cpu-nvidia.zip) · [30件の比較と時間内訳](results/gpu.md) · [Excel](results/cpu-gpu.xlsx)

## どちらを使うか

| 用途 | 実行するファイル | PrePoMax で選ぶファイル |
|---|---|---|
| 高速化CPUだけ | Try_CalculiX_224.cmd | solver/ccx-auto-launch.exe |
| 高速化CPUとNVIDIA GPUを自動選択 | Try_NVIDIA_GPU.cmd | SolverGPU/CCX_Auto.exe |

1. Windows x64 の PrePoMax 3.0.0 を用意します。GPUを使う場合は先に [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/) の「C++ によるデスクトップ開発」、MSVC v143、Windows SDK、[Visual C++ x64 ランタイム](https://learn.microsoft.com/ja-jp/cpp/windows/latest-supported-vc-redist)、[CUDA Toolkit 12.9](https://developer.nvidia.com/cuda-toolkit-archive) 一式、対応するNVIDIAドライバーを導入します。AMD・Intel GPUには対応していません。
2. [必要なソフトウェアと使用条件](GPU.md)を確認し、ZIP を書込み可能な短いパスに展開します。上のどちらかをダブルクリックして PrePoMax フォルダーを選びます。初回はネット接続が必要で、公式ソースや依存物の取得とビルドに数分かかります。GPU版は NVIDIA から cuDSS 1.0.0.35 を取得し、ハッシュを確認します。
3. 梁の試験で変位 0.040 mm と応力 42 MPa を確認します。GPU版ではGPUの選択結果と実際の求解も確認します。作成されたフォルダー一式をそのまま保管してください。
4. PrePoMax の **Tools → Settings → Solver → CalculiX executable** で元のパスを控えてから、画面に表示された実行ファイルを選択します。ジョブ固有の設定も確認してください。元のパスを選び直すと従来版に戻せます。

## 対象と注意点

GPU 対象は対応する静解析 `*STATIC,SOLVER=PARDISO` です。自動モードでは明示節点数が14,000以下の小型モデルや、判別できる対象外の解析を高速化CPUへ回します。入力の読取り異常や計算開始後の失敗は自動再実行しません。実行ログの `backend=` と `selected=` で実際の経路と機種を確認してください。

実験版のため同じ入力で変位、応力、反力、収束履歴を確認してください。混合精度での出力差に注意が必要です。精度が重要な場合は `CCX_GPU_ENGINE=fp64` で再確認するかCPU版を使ってください。複数GPUの選択や旧CPU版への追加導入は [GPU.md](GPU.md) に記載しています。

3070の30件は移植元F版の実測です。5070は未実測で、数値分解と求解だけがメモリ帯域比の1.5倍になると仮定しています。準備はログ作成から最初のFRDファイル作成まで、本体は残り時間の推定です。
