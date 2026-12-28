# 正式批次與圖表

以下設定依團隊目前的提案準備，正式數據應在參數定案後產生。腳本需要已建置的 `dag_cli`、`sched_file_worker`，圖表另需 Python Matplotlib。正式批次請使用新的 Release build。

```sh
cmake -S . -B build-formal -DCMAKE_BUILD_TYPE=Release
cmake --build build-formal -j

# 兩個 CCR、各兩張圖，驗證流程
python3 -B experiments/formal.py --build build-formal \
  --out build-formal/smoke --graphs 2 --ccrs 1 10 --include-r0
python3 -B experiments/plot_formal.py build-formal/smoke \
  --out build-formal/smoke-plots
```

圖表使用 Matplotlib；在目前的 Python 環境安裝該套件後執行。PNG 和 PDF 各產生一份。圖形的誤差棒為跨 DAG 的一個標準誤；每個 CCR 少於兩張圖時無法估計標準誤。少量圖的結果供流程驗證。

正式規模透過 `--graphs 300` 明確指定。預設使用五個 CCR、100 個任務、2P＋4E、平均 E/P 時間比 2、σ = 0.3、L = 0、頻寬 = 1、Juno r2 相對功率 526／48／117／33。也可用 `--ccrs`、`--start-seed`、`--tasks`、`--ratio` 和 `--sigmas` 指定設定。這些值應與團隊定案一致。

預設五個 CCR、單一 σ、300 張圖的計畫共 **405,000 個 run**，啟動時會先顯示預計數量。增加 σ 會等比例增加 run 數。每個 run 都保存任務與邊的 CSV，正式執行前需準備足夠儲存空間。

`--include-r0` 選擇加入 Juno r0 功率敏感度；不加時維持原本的 r2 批次。r0 使用 P active／idle = 616／15、E active／idle = 93／6（相對功率），只重跑 weighted-wait：各 CCR 的 β = 1，以及 CCR 1 的 β = 0／0.25／0.5／1／1.5／2；bias = ±0.2、λ = 0、k = 1.2、γ = δ = 0。沿用每個 r2 批次的圖與逐圖 seed。五個 CCR、300 張圖、單一 σ 時增加 3,000 個 run，合計 408,000。這是可選的敏感度分析，速度比不是 2 時不能啟用。

`analysis/juno_r0_pairs.csv` 逐圖比較 r0／r2 的 makespan 和運算、閒置、總能耗；`juno_r0_summary.csv` 記錄逐圖比值的平均、樣本標準差與標準誤。`r0_source=rerun` 是 r0 功率下重新排程的 weighted-wait；`recomputed` 表示其他策略沿用 r2 的排程，以 `cores.csv` 中 P／E 各核心的運算及閒置能耗，分別依 r0/r2 的對應功率比換算，因此不包含排程變化。換算受 CSV 輸出精度影響。兩組必須有一致的 DAG 雜湊、seed 與參數。圖表多出按 CCR 的總能耗比，以及 CCR 1 的 weighted-wait β 對 makespan 和總能耗比；誤差棒依逐圖比值計算。這些功率沒有已確認的物理單位，能耗僅能作相對比較，不能標成 W 或 J。

改用非 2 的 E/P 時間比作速度敏感度分析時，不執行 β 掃描，也不輸出能耗比較圖。原始 CSV 仍保留模型計算的能耗欄位。

每個 CCR 以相同 seed 編號生成對應圖，各圖的所有策略與參數共用該 seed。每個 CCR 分開存放圖、seed-map 和批次：

- `main` 掃 bias 0／±0.2／±0.4 和 λ 0／0.2，k = 1.2、β = 1。
- `deadline-1.1` 與 `deadline-1.5` 各掃三種 bias，λ = 0、β = 1。各 k 重新執行，讓依 deadline 排序的策略也使用正確期限。
- CCR = 1 另跑 `ema-sensitivity`，含 λ = 0／0.1／0.3 及三種 bias，以及 `beta`，掃 β = 0／0.25／0.5／1／1.5／2，bias = ±0.2、λ = 0。

所有批次使用 γ = δ = 0 並停用 viewer。批次中的 λ = 0 對照會自動保留，故不同目錄可能含相同控制組；**不要把這些目錄的原始 CSV 直接合併**。圖表程式會從各目錄選取對應條件，避免重複計數。

`study.json` 記錄參數、Git commit、工作目錄是否乾淨、腳本與可執行檔雜湊、預計 run 數及完成狀態。`commands.jsonl` 記錄每個實際啟動的命令；各批次的 manifest 記錄圖檔雜湊。圖表目錄的 `figures.json` 記錄輸入研究摘要與繪圖腳本的雜湊。若模擬或報表失敗，已產生的目錄和原始資料保留供檢查，圖表程式只接受完成的批次。每次執行使用新的輸出目錄。

圖表涵蓋策略 makespan、運算加閒置總能耗、任務與 DAG 逾期率、PEFT 四組消融、離線建表加引擎決策耗時、EMA 比值與 λ 敏感度、β 取捨，以及各 CCR 的 deadline。圖上的排程耗時沿用現有計時，未包含 `rank_u` 前處理及 ready queue 優先序計算。
