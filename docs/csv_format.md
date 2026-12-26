# CSV 格式（runs／tasks／cores／transfers）

C 寫出，D 的分析與 GUI 只讀這四份。範例：`tests/expected/csv/`。

> **狀態：提案，待 D 確認。** 只有 tasks.csv 的時間欄名（ready…lft）取自 12/15 工作包，其餘欄位由 C 提出。見文末清單。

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
| energy_idle | 閒置能耗。**目前留空**，等 B 的閒置功率 |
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
| dispatch | 被指派、核心開始保留的時間 |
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
| idle | 沒有任務的時間 |
| energy_dynamic | 該核心的運算能耗 |
| energy_idle | **目前留空**，等 B 的閒置功率 |

busy + wait + idle = makespan。閒置能耗的時間是 makespan − busy，也就是 **wait + idle**，不只 idle。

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

## 待 D 確認

1. 欄名與欄位是否符合「決策整合（12/15）」。
2. `dag_deadline_miss` 的定義：任一出口任務超過自己的 lft。
3. `policy`／`variant` 的命名方式（建議見 `docs/cost_model.md`），是否足以區分 HEFT、PEFT 與插入版本。
4. 參數掃描設定另存一份檔案是否可行。
