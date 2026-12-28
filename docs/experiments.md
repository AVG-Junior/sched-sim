# D-part 批次實驗與甘特圖

## 執行實驗

在 repo 根目錄的 Linux 或 WSL shell 執行，需要 CMake、C 編譯器和 Python 3。Python 分析與離線 GUI 均使用標準函式庫或瀏覽器內建功能。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
python3 experiments/batch.py --build build --out build/report
```

預設用論文的 10 任務、3 核心範例，交叉執行 5 個 seed 與 3 個 σ（0、0.3、0.8）。每組有 18 種排程設定。每組依 seed 輪替第一個執行的策略，所有量測循序執行。預設 λ = 0、bias = 1。fixture 的任務 deadline 與單位運算功率是測試設定。

### Baseline 與 PEFT 消融

- `fifo-eft` 依任務進入 ready queue 的順序派工，`edf-eft` 優先處理有 deadline 且期限最早的任務，deadline 同分以任務 ID 決定。兩者都從閒置核心選最小 EFT，核心同分取編號小者。
- 若工作負載沒有期限，`edf-eft` 的所有任務同優先序，依任務 ID 決定派工順序。
- `static-pets` 依 DAG 層、平均執行成本（ACC）、後繼通訊成本總和（DTC）與最大前驅 rank 排序，在每顆核心找可插入的時段，選最早完成者。保留論文表格中的小數 rank，rank 同分用較低 ACC 再比任務 ID，核心同分取編號小者。[PETS 論文](https://par.cse.nsysu.edu.tw/resource/paper/2020/200908/Performance%20Effective%20Task%20Scheduling%20Algorithm%20for%20Heterogeneous.pdf)

四組消融都只考慮閒置核心，沿用同一批次的 DAG、核心、seed、σ、EMA 和 bias，`dynamic-eft` 為共同對照。

| 就緒任務優先序 | 選核用 EFT | 選核用 EFT＋OCT |
| --- | --- | --- |
| `rank_u` | `dynamic-eft` | `dynamic-peft-core-only` |
| `rank_oct` | `dynamic-peft-rank-only` | `dynamic-peft` |

三個使用 OCT 的版本都記錄建表耗時。原本的等待版及靜態 `not-before` 版本仍有各自的配對結果。

每次執行指定一個新的輸出目錄。批次先檢查輸入，再建立目錄及 manifest。模擬器回報失敗時保留該筆 rc，執行或分析中斷時保留已產生的原始資料。

```sh
python3 experiments/batch.py --build build --out build/weight-sweep \
  --seeds 11 12 13 --sigmas 0 0.1 0.5 --p-cores 1 \
  --weights 0 0 0 --weights 2 1 0.5
```

三個權重依序為 β、γ、δ。每一組權重都會重跑 18 種排程設定，settings.csv 的權重欄位標記這組實驗條件，只有 weighted 使用這些數值。manifest.json 記錄工作負載與掃描軸。

```sh
python3 experiments/batch.py --build build --out build/adaptation-sweep \
  --seeds 11 12 13 --sigmas 0 0.3 0.8 \
  --ema-lambdas 0 0.2 --bias-amplitudes 0 0.2 0.4
```

每個策略共用同一組任務類型 × P/E 的 bias，分別在 `1 ± amplitude` 內均勻抽樣。bias 使用獨立於執行雜訊的亂數流，並在不同 λ、σ、幅度間保留相同的亂數樣本。幅度為 0 時所有因子為 1。EMA 掃描一律包含 λ = 0 的對照，實驗也保留 bias = 0 的組別。整合 #17 的引擎依任務類型與 P／E 更新 EMA。

### 讀取 A 的 .dag 檔

可以將 A 的 checkout 路徑交給 CMake，與本分支的模擬引擎一起建置。若已整合 A 的 `dag` target，建置系統會直接使用它。

```sh
git worktree add --detach ../sched-dag-a origin/feat/a-dag-module
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSCHED_DAG_SOURCE_DIR=../sched-dag-a
cmake --build build -j
python3 experiments/batch.py --build build --out build/file-report \
  --dag ../sched-dag-a/data/heft_paper_10nodes.dag --seeds 1 2 --sigmas 0 0.4
```

`--dag` 可一次列多個不同檔名的圖。兩欄成本檔必須指定 `--e-cores`。其他欄數在省略 `--e-cores` 時，每欄對應一個實體核心，`--p-cores` 標記前幾欄為 P，其餘為 E。

對只有 P、E 兩個成本欄位的圖，可用 `--p-cores 2 4 --e-cores 4` 比較 2P＋4E 和 4P＋4E。每次載入都用 A 在 #6 提供的 `dag_export_csr_for_cores()` 依當次核心數重算 rank_u。指定正值 `--graph-deadline` 時，A 會在算完 rank_u 後重新分配任務期限。預設值 0 沿用檔案中的期限。

`--comm-latency`（μs）與 `--comm-bandwidth`（bytes/μs）會同時傳給 A 的匯出和模擬模型，預設為 0 和 1。`--ccr` 指定這批圖的 CCR 標籤，供報表分組。這是使用者提供的圖生成條件，請確認與輸入圖一致。三項寫入 `settings.csv` 與 `manifest.json`。未指定 CCR 時留空並顯示警告，不會自動推測。

正式實驗可用 `--seed-map seeds.csv` 指定每張圖一個 seed，CSV 欄位為 `dag_id,seed`，圖名使用 DAG 檔名的 stem。同一批不同圖的 seed 不可重複，不同 CCR 批次可以對應使用相同 seed。相同圖的各策略及掃描條件共用該 seed。`--deadline-k 1.5` 依每張圖、每種核心配置的靜態 HEFT 預估 makespan 乘以 k 分配期限，與 `--graph-deadline` 擇一。各圖的平均與跨圖樣本標準差另存 `summary_across_dags.csv`。

`--power P_ACTIVE P_IDLE E_ACTIVE E_IDLE` 可設定 B 的功率，例如 `--power 3 0.3 1 0.1`。各 run 的實際模型與功率記在 `settings.csv`。大批次可加 `--no-viewer`，並分開執行 EMA、β 和 CCR 掃描。

批次開始前先檢查各 DAG 與核心配置。開始執行後，原始 CSV 和 `manifest.json` 寫入指定目錄，報表或後續 run 失敗時保留已寫入的檔案。CSV 總大小超過 32 MiB 時自動略過 viewer。跨圖 EMA 比值以每張圖的 EMA makespan 除以相同條件下 λ = 0 的 makespan，再計算平均與標準誤。

以 B 的模型進行功率或 weighted 策略實驗時，確認 `settings.csv` 的 `model` 是 `module-b`。此模式呼叫 B 的 `sched_model_set()`、`sched_model_set_times()` 和 `bias_build()`，功率取自 B 的預設值或命令列。引擎支援 `idle_power` 且連結 B 時，批次會提供 P／E 閒置功率，輸出閒置與總能耗。參考模型的運算功率各為 1，功率參數以 `settings.csv` 為準。

跨核傳輸由 `--comm-latency` 和 `--comm-bandwidth` 指定，同核傳輸時間為 0。功率取決於實際連結的模型與 `--power`；預設通訊參數為 L = 0、頻寬 1 byte/μs。檔案輸入會在 manifest.json 留下原始路徑與內容指紋。

## D1 靜態排程交接

HEFT、PEFT、CPOP 建表成功後都回傳同一種 `StaticPlan`。C 可從同一份 plan 取得核心順序與預估時間。

| 欄位 | 讀取方式 |
| --- | --- |
| `table` | `core_off[c]` 到 `core_off[c+1]`（不含）是 core c 在 `seq` 的範圍。每格 `seq[k]` 是任務 ID。 |
| `planned_start` | 長度為 `table.v`，用 0-based 任務 ID 索引。例如 `plan.planned_start[plan.table.seq[k]]`。 |
| `planned_finish` | 同樣依任務 ID 索引。兩個時間欄位都用有限、非負的 `double`，單位為 μs。 |

呼叫端負責保留 plan。現有模擬將 `&plan.table` 傳給 `Config.table`，匯出時將兩個時間陣列傳給 `CsvRunInfo.planned_start`／`planned_finish`。模擬和匯出都結束後，才呼叫 `sched_static_free(&plan)`。C 可以唯讀借用陣列，無須複製，也不需經過 CSV。

批次工具的 `not-before` 版本將 `planned_start` 傳給 `RunOptions.not_before`。任務仍須等核心可用、前驅資料到齊，核心在計畫時間前保持閒置。eager 版本的 `Config.table` 提供核心與順序，計畫時間用於記錄與顯示。

## 量測與報表

- **settings.csv** 以 `run_id` 對應引擎 CSV，`case_id` 識別同次策略配對。另記錄 EMA 的 λ、bias 幅度及 `offline_plan_us`。靜態策略計整份排程建表時間，使用 OCT 的動態策略各自在 run 前建一次 OCT，只計 OCT 建表時間。HEFT 使用上游算好的 rank_u。讀圖、rank_u 前處理、CSV 輸出和模擬執行都在建表計時區間之外。
- **paired.csv** 每個成功 run 一列。總排程耗時為離線建表加上引擎線上決策耗時（`sched_time_us`）。純線上策略只計後者。需要建表但耗時缺失時，總耗時留空。`non_compute_us` 是所有核心的等資料與閒置時間總和，`delta_non_compute_us` 以相同方式扣掉對照組。比較 eager 與 `not-before` 時用這個合計。
- **summary.csv** 依 DAG、CCR、通訊延遲與頻寬、σ、P/E 數、成本權重、λ、bias 幅度、模型、功率、deadline k／固定期限、策略與 variant 分組，跨 seed 統計。同圖、同條件、同 seed 與策略的重複 run 會使分析報錯，請先移除重複資料。舊版 CSV 若缺少 CCR 或通訊設定，須按原始實驗條件分開分析，缺少的值不會自動推測。任務逾期率分母只計成功 run 中有 deadline 的任務。DAG 逾期率分母只計有出口 deadline 的成功 run。`total_sched_samples` 是具有完整排程耗時的樣本數。
- **配對比較** 動態 PEFT 與 EFT 配對。動態 PEFT-wait、weighted-wait 和 EFT-wait 使用 EFT-wait 為對照。各靜態策略的 `not-before` 版本使用自己的 eager 版本為對照。開啟 EMA 時，另用 `ema_control_run_id` 記錄同策略、同 variant、同 seed、同 bias 幅度與其餘相同條件下的 λ = 0 run。`delta_makespan_us` 與 `ema_delta_makespan_us` 都是策略減對照。`speedup` 是對照除以策略。找不到唯一且成功的對照時，配對欄位留空。

既有引擎 CSV 也能獨立產生報表：

```sh
python3 experiments/analyze.py tests/expected/csv --out build/example-report
```

## 開啟與操作 GUI

直接用瀏覽器開啟報表目錄中的 **viewer.html**。該檔已內嵌這批資料，可離線開啟。在 repo 中也可直接開啟 **gui/index.html**，按「匯入 CSV」同時選取同一批的 runs、tasks、cores、transfers 四個 CSV，選取 settings.csv 可顯示離線時間及總排程耗時。

左側可依策略、DAG 或 run ID 搜尋。甘特圖每列是一顆核心，斜線區段是派工後等資料（dispatch 到 start），實色區段是運算（start 到 finish），虛線是靜態計畫。點選任務可查看資料到齊時間、截止時間、前驅任務和傳輸量。所有 task/core ID 沿用 CSV 的 0-based 編號，失敗的 run 會顯示錯誤碼。

比較時在「對照策略」選取右欄。選單只列出同一 DAG、seed、σ、P/E 配置的成功 run。有 settings.csv 時，也要求相同的 case_id。雙欄共用時間刻度，圖上方顯示右欄減左欄的 makespan 差。點選任一欄的任務會在兩欄同步標示該任務，明細顯示點選那一欄的資料。
