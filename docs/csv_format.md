# CSV 格式（runs／tasks／cores／transfers）

C 寫出這四份，D 的分析與 GUI 讀取它們；批次工具的結果另有 `settings.csv`，搬移或合併時要一起帶上（見文末）。範例：`tests/expected/csv/`。

> D 的批次分析與 GUI 已採用此格式。tasks.csv 的時間欄名（ready…lft）取自 12/15 工作包，其餘為 repo 的介面約定。

## 共通規則

- 編碼 ASCII、逗號分隔、換行 `\n`、第一列是欄名。文字只含 `[A-Za-z0-9_.-]`，不需要引號。
- **空欄 = 沒有資料**，不等於 0。
- 編號從 0 開始：論文的 n1 是 task 0，P1 是 core 0。P-core 排在前面。
- 時間單位 μs，固定三位小數；其他小數最多 9 位有效數字。
- 四份檔以 `run_id` 關聯，tasks 再加 `task`、cores 再加 `core`。一份檔可放多次 run。
- 列的順序：run 依寫入順序；tasks、cores 依編號；transfers 依 `src`，再依 DAG 的邊順序。

## runs.csv（每次 run 一列）

| 欄 | 說明 |
|---|---|
| run_id | 呼叫端給，不可重複 |
| dag_id | 呼叫端給；同一張 DAG 用同一個，才能跨 policy 配對比較 |
| policy | policy 名稱。照表執行時由呼叫端命名（如 `static-heft`、`static-peft`），沒給就是 `static-table` |
| variant | 選填，區分同一 policy 的不同參數設定 |
| seed, sigma | 執行時間雜訊的種子與變異係數 |
| n_p, n_e | P-core、E-core 數 |
| v, e | 任務數、邊數 |
| rc | 0 = 成功；負數 = `scheduler.h` 的 `SCHED_ERR_*` |
| makespan | 最後一個任務的完成時間 |
| energy_dynamic | 運算能耗總和（單位依 B 的 `energy()`） |
| energy_idle | 閒置能耗，各核心加總，單位同 energy_dynamic。沒給 `RunOptions.idle_power` 時留空 |
| cross_core_edges | 兩端在不同核心的邊數（即 `Result.migrations`），包含 0 bytes 的邊 |
| transfer_volume | 上述邊的資料量總和 |
| task_deadline_miss | 超時的任務數；沒有任何 deadline 時留空。分母是 tasks 中 `lft` 非空的列數 |
| dag_deadline_miss | 任一出口任務超時 = 1，否則 0；出口任務都沒有 deadline 時留空 |
| sched_time_us | 排程決策的實際耗時（牆鐘），每次執行都不同，不可拿來比對。範例檔中留空 |

失敗的 run（`rc` 不為 0）只有這一列，指標留空，其他三份檔沒有對應的列。

- `sched_time_us` 包含選核、派工，以及期間呼叫的 `est_time()`、`energy()`、`comm_time()`；**不含** `priority()`，也不含照表執行前的離線排程時間。比較排程負擔時，HEFT／PEFT 的離線時間要由 D 另外加上。
- 若 DAG 有虛擬入口／出口（時間 0、邊 0 bytes），它們會計入 v、e、cross_core_edges 與超時的分母。要排除時，在 transfers 篩選 `bytes > 0`（也會排除真正的 0 bytes 相依邊），或改用 transfer_volume。

## tasks.csv（每任務一列）

| 欄 | 說明 |
|---|---|
| run_id, task | |
| type | `Dag.task_type`，沒有則留空 |
| core | 執行的核心 |
| ready | 所有前驅完成的時間 |
| dispatch | 被指派、核心開始保留的時間；照表且設定 `not_before` 時不早於該時間 |
| data_ready | 資料到齊的時間；可能早於 dispatch |
| start, finish | 實際運算起訖 |
| planned_start, planned_finish | 靜態排程的規劃時間；呼叫端沒給則留空 |
| lft | deadline；沒有則留空 |
| miss | finish 是否超過 lft（1／0）；沒有 deadline 則留空 |
| est | 預估執行時間，不含雜訊。實際時間是 finish − start |
| energy | 該任務的運算能耗 |
| est_ema | 派工當下排程器採用的預估；沒開 EMA 時等於 est |
| bias | 實際套用的系統性偏差，沒有則為 1。est × bias = 不含雜訊的真實時間 |

預測誤差請用 est_ema 對 est × bias 比較；拿 finish − start 比會混入雜訊。比較不同 policy 前，先確認 bias 用的是同一張表。

甘特圖：**等待段是 dispatch → start，運算段是 start → finish**。不要用 data_ready − dispatch，會得到負值。

## cores.csv（每核心一列）

| 欄 | 說明 |
|---|---|
| run_id, core | |
| kind | `P` 或 `E` |
| n_tasks | 執行的任務數 |
| busy | 運算時間 |
| wait | 已保留、等資料的時間 |
| idle | 沒有任務的時間，包含照表時等待 `not_before`；因此有無 `not_before` 的 run 之間，wait 與 idle 不可分開比較 |
| energy_dynamic | 該核心的運算能耗 |
| energy_idle | 閒置功率 ×（wait ＋ idle）；沒給 `idle_power` 時留空 |

busy + wait + idle = makespan。閒置能耗的時間是 makespan − busy，也就是 **wait + idle**，不只 idle。

總能耗 = energy_dynamic + energy_idle。energy_idle 留空時**不可當成 0**，也不能用能耗比較 policy。有值的範例在 `tests/expected/csv_idle_energy/`，只含 runs 與 cores 兩份，不能直接交給分析工具或 GUI。

## transfers.csv（每條 DAG 邊一列）

| 欄 | 說明 |
|---|---|
| run_id, src, dst | 邊的兩端任務 |
| src_core, dst_core | 兩端任務所在核心 |
| bytes | 邊的資料量 |
| start | src 的完成時間 |
| arrive | 資料到達時間；同核心時等於 start |

- **包含同核心的邊**，因此可以還原整張 DAG。只看跨核心傳輸時，篩選 `src_core != dst_core`。
- start 可能早於 dst 的 dispatch。模型假設資料在 src 完成時就開始傳，這不是錯誤。

## 數值精度

各時間分別四捨五入到 0.001，因此從 CSV 重算 busy + wait + idle 與 makespan 最多差 0.002。判斷是否超時請用 `miss`，不要自己比較 finish 與 lft：finish 超過 lft ＋ 10⁻⁹ × makespan 才算超時，避免剛好準時的任務因浮點捨入被誤判。

## C 端用法

```c
RunTrace tr;
Result res;
int rc = run_traced(&cfg, &res, NULL, &tr);
CsvRunInfo info = {.run_id = "r0001", .dag_id = "heft10", .policy = "static-heft"};
int io = csv_write_run(&files, &info, &cfg, rc, &res, &tr); /* 表頭先用 csv_write_headers() 寫一次 */
run_trace_free(&tr);
```

參數掃描的設定值（k、CCR、成本權重等）請另存一份以 `run_id` 為鍵的檔案，不要加進 runs.csv，否則每多一個參數就要改格式。

## D 端採用的約定

- 沿用四表表頭與 run_id。dag_deadline_miss 沿用引擎的出口任務定義；任務逾期率用 task_deadline_miss 和有效 lft 筆數。
- 插入式靜態基準分別命名為 `static-heft` 與 `static-peft`。weighted 的核心選擇模式以 variant 的 `idle` 或 `wait` 區分。
- 批次工具另寫 `settings.csv`，以 `run_id` 對應，保存 case_id、offline_plan_us、β、γ、δ、ema_lambda、bias_amplitude、model、四個功率（p_active、p_idle、e_active、e_idle）、deadline_k 與 graph_deadline。
- 分析與 GUI 也支援只有引擎四表的舊資料，但 `analyze.py` 少了 `settings.csv` 就分不出上述條件：不同 λ、bias、β 的 run 會平均成同一列，而且不會警告。

實驗指令與各時間欄位的計算方式見[批次實驗說明](experiments.md)。與團隊 12/15 工作包的完整交付清單仍以原文為準。
