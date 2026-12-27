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

每個策略共用同一組任務類型 × P/E 的 bias，分別在 `1 ± amplitude` 內均勻抽樣。bias 使用獨立於執行雜訊的亂數流，並在不同 λ、σ、幅度間保留相同的亂數樣本。幅度為 0 時所有因子為 1。工具會自動加入 λ = 0 的對照；bias = 0 不會自動加入，`--bias-amplitudes` 要自行列出 0。整合 #17 的引擎依任務類型與 P／E 更新 EMA。

### 讀取 A 的 .dag 檔

A 與 B 的模組已在 repo 內，直接建置即可。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
python3 experiments/batch.py --build build --out build/file-report \
  --dag data/heft_paper_10nodes.dag --seeds 1 2 --sigmas 0 0.4
```

`--dag` 可一次列多個不同檔名的圖。兩欄成本檔必須指定 `--e-cores`。其他欄數在省略 `--e-cores` 時，每欄對應一個實體核心，`--p-cores` 標記前幾欄為 P，其餘為 E。

對只有 P、E 兩個成本欄位的圖，可用 `--p-cores 2 4 --e-cores 4` 比較 2P＋4E 和 4P＋4E。每次載入都用 A 在 #6 提供的 `dag_export_csr_for_cores()` 依當次核心數重算 rank_u。指定正值 `--graph-deadline` 時，A 會在算完 rank_u 後重新分配任務期限。預設值 0 沿用檔案中的期限。

`--comm-latency`（μs）與 `--comm-bandwidth`（bytes/μs）會同時傳給 A 的匯出和模擬模型，預設為 0 和 1。兩者與 `--graph-deadline` 都記錄在 `manifest.json`；前兩項不在 `settings.csv`，分析時也不會分組，不同通訊設定的結果不可合併。`SCHED_DAG_SOURCE_DIR` 與 `SCHED_MODEL_SOURCE_DIR` 是整合前的選項，現在設定了也沒有作用。

正式實驗可用 `--seed-map seeds.csv` 指定每張圖一個 seed，CSV 欄位為 `dag_id,seed`，圖名使用 DAG 檔名的 stem。相同圖的各策略及掃描條件共用該 seed。`--deadline-k 1.5` 依每張圖、每種核心配置的靜態 HEFT 預估 makespan 乘以 k 分配期限，與 `--graph-deadline` 擇一。各圖的平均與跨圖樣本標準差另存 `summary_across_dags.csv`，跨圖摘要假設輸入的圖屬於同一實驗條件，CCR 請分批執行。

`--power P_ACTIVE P_IDLE E_ACTIVE E_IDLE` 可設定 B 的功率，例如 `--power 3 0.3 1 0.1`。各 run 的實際模型與功率記在 `settings.csv`。大批次可加 `--no-viewer`，並分開執行 EMA、β 和 CCR 掃描。

批次開始前先檢查各 DAG 與核心配置。開始執行後，原始 CSV 和 `manifest.json` 寫入指定目錄，報表或後續 run 失敗時保留已寫入的檔案。CSV 總大小超過 32 MiB 時自動略過 viewer。跨圖 EMA 比值以每張圖的 EMA makespan 除以相同條件下 λ = 0 的 makespan，再計算平均與標準誤。

以 B 的模型進行功率或 weighted 策略實驗時，確認 `settings.csv` 的 `model` 是 `module-b`。此模式呼叫 B 的 `sched_model_set()`、`sched_model_set_times()` 和 `bias_build()`，功率取自 B 的預設值或命令列。引擎支援 `idle_power` 且連結 B 時，批次會提供 P／E 閒置功率，輸出閒置與總能耗。參考模型的運算功率各為 1，功率參數以 `settings.csv` 為準。

跨核傳輸由 `--comm-latency` 和 `--comm-bandwidth` 指定，同核傳輸時間為 0。功率取決於實際連結的模型與 `--power`；預設通訊參數為 L = 0、頻寬 1 byte/μs。檔案輸入會在 manifest.json 留下原始路徑與內容指紋。

### 正式批次（40 格）

參數取自 [cost_model.md](cost_model.md) 的「B 的建議參數」，目前仍待定案；參數若有更動，這裡的指令要一起改。在 repo 根目錄用 bash 執行：

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j

out=build-release/formal
mkdir -p $out/dag
for ccr in 0.1 1 2 5 10; do
  n=300
  if [ $ccr = 1 ]; then n=1000; fi
  for s in $(seq 1 $n); do
    ./build-release/dag_cli main -v 100 -ratio 2 -ccr $ccr -s $s -o $out/dag/ccr${ccr}_s$s.dag >/dev/null
  done
done

batch() { # 名稱 CCR 第一張圖 最後一張圖 其餘參數
  local name=$1 ccr=$2 first=$3 last=$4 s
  local dags=()
  shift 4
  echo dag_id,seed >$out/$name-seeds.csv
  for s in $(seq $first $last); do
    dags+=($out/dag/ccr${ccr}_s$s.dag)
    echo ccr${ccr}_s$s,$s >>$out/$name-seeds.csv
  done
  python3 experiments/batch.py --build build-release --out $out/$name \
    --dag "${dags[@]}" --seed-map $out/$name-seeds.csv \
    --p-cores 2 --e-cores 4 --sigmas 0.3 --deadline-k 1.2 \
    --power 526 48 117 33 --no-viewer "$@"
}

# 24 格：CCR 0.1、2、5、10
for ccr in 0.1 2 5 10; do
  batch ccr$ccr $ccr 1 300 --weights 1 0 0 --bias-amplitudes 0 0.2 0.4 --ema-lambdas 0 0.2
done
# 12 格：CCR 1，拆成前 300 張與其餘 700 張
batch ccr1-a 1 1 300 --weights 1 0 0 --bias-amplitudes 0 0.2 0.4 --ema-lambdas 0 0.1 0.2 0.3
batch ccr1-b 1 301 1000 --weights 1 0 0 --bias-amplitudes 0 0.2 0.4 --ema-lambdas 0 0.1 0.2 0.3
# 4 格：CCR 1 的 β 掃描
batch ccr1-beta 1 1 300 --weights 0.25 0 0 --weights 0.5 0 0 --weights 1.5 0 0 --weights 2 0 0 \
  --bias-amplitudes 0.2 --ema-lambdas 0
```

每批結束時應顯示 `0 failed`。各目錄的 `summary_across_dags.csv` 就是該批的跨圖結果；CCR 1 還要合併兩次：

```bash
merge() { # 新目錄 來源目錄…
  local to=$1 f d
  shift
  mkdir $to
  for f in runs tasks cores transfers settings; do
    cp $1/$f.csv $to/$f.csv
    for d in "${@:2}"; do tail -n +2 $d/$f.csv >>$to/$f.csv; done
  done
}

merge $out/ccr1-all $out/ccr1-a $out/ccr1-b
python3 experiments/analyze.py $out/ccr1-all --out $out/ccr1-all-report
merge $out/ccr1-weights $out/ccr1-a $out/ccr1-beta
python3 experiments/analyze.py $out/ccr1-weights --out $out/ccr1-weights-report
```

| 要看什麼 | 用哪一份 |
| --- | --- |
| CCR 1 的 bias 與 λ（1000 張圖） | `ccr1-all-report` |
| CCR 之間的比較（各 300 張圖） | `ccr1-a` 與 `ccr0.1`、`ccr2`、`ccr5`、`ccr10` |
| β 的比較（300 張圖，bias ±0.2、λ = 0） | `ccr1-weights-report` |

- 只有上面兩組可以合併。不同 CCR 合併後會平均成同一列，而且不會警告。
- 同一組圖的 λ 要放在同一批。每批都會自動加跑 λ = 0，分批再合併會讓對照重複，EMA 比值變成空白，或只算到部分的圖。
- 不同圖要用不同 seed，工具不會檢查。bias 表只由 seed 決定，seed 相同的圖會用到同一組 bias。
- 先看 `graphs` 欄是否等於預期的圖數，再使用結果。中斷的批次不會續跑，也沒有標記，請刪掉該目錄重跑。
- 共 367,200 個 run。原始資料約 14 GB，兩次合併再多約 11 GB，分析完可刪掉 `ccr1-all` 與 `ccr1-weights`。
- 一定要用 Release。README 的測試指令建出的是 Debug，排程耗時約為兩倍，manifest 也不會記錄。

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
- **summary.csv** 依 DAG、σ、P/E 數、成本權重、λ、bias 幅度、模型、功率、deadline k／固定期限、策略與 variant 分組，跨 seed 統計。舊版 CSV 若缺少這些設定，須按原始實驗條件分開分析。任務逾期率分母只計成功 run 中有 deadline 的任務。DAG 逾期率分母只計有出口 deadline 的成功 run。`total_sched_samples` 是具有完整排程耗時的樣本數。
- **配對比較** 動態 PEFT 與 EFT 配對。動態 PEFT-wait、weighted-wait 和 EFT-wait 使用 EFT-wait 為對照。各靜態策略的 `not-before` 版本使用自己的 eager 版本為對照。開啟 EMA 時，另用 `ema_control_run_id` 記錄同策略、同 variant、同 seed、同 bias 幅度與其餘相同條件下的 λ = 0 run。`delta_makespan_us` 與 `ema_delta_makespan_us` 都是策略減對照。`speedup` 是對照除以策略。找不到唯一且成功的對照時，配對欄位留空。

既有引擎 CSV 也能獨立產生報表：

```sh
python3 experiments/analyze.py tests/expected/csv --out build/example-report
```

## 開啟與操作 GUI

直接用瀏覽器開啟報表目錄中的 **viewer.html**。該檔已內嵌這批資料，可離線開啟。在 repo 中也可直接開啟 **gui/index.html**，按「匯入 CSV」同時選取同一批的 runs、tasks、cores、transfers 四個 CSV，選取 settings.csv 可顯示離線時間及總排程耗時。

左側可依策略、DAG 或 run ID 搜尋。甘特圖每列是一顆核心，斜線區段是派工後等資料（dispatch 到 start），實色區段是運算（start 到 finish），虛線是靜態計畫。點選任務可查看資料到齊時間、截止時間、前驅任務和傳輸量。所有 task/core ID 沿用 CSV 的 0-based 編號，失敗的 run 會顯示錯誤碼。

比較時在「對照策略」選取右欄。選單只列出同一 DAG、seed、σ、P/E 配置的成功 run。有 settings.csv 時，也要求相同的 case_id。雙欄共用時間刻度，圖上方顯示右欄減左欄的 makespan 差。點選任一欄的任務會在兩欄同步標示該任務，明細顯示點選那一欄的資料。
