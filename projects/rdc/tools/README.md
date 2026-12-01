# RDC tools: DME metric sync

These tools keep RDC's fields in step with the metrics that AMD Device Metrics
Exporter (DME) publishes. All of them run from
`.github/workflows/rdc-dme-sync-check.yml`.

| File | Purpose |
|---|---|
| `dme_rdc_metric_mapping.json` | One row per DME metric: the RDC field it maps to, or why it stays `missing` or `skipped`. |
| `dme_rdc_metric_sync_check.py` | Compares DME, the mapping and `rdc.h`. Reports new DME metrics, rows whose RDC field is gone, and rows whose DME metric is gone. |
| `dme_rdc_sync_agent.py` | The workflow's steps (`resolve`, `plan`, `pr-check`, `run`, `publish`, `assert-pr`, `tidy`) and a local `validate`. |
| `dme_rdc_sync_agent_prompt.md` | The agent's task. |
| `dme_rdc_llm_proxy.py` | The local proxy that holds the gateway key for the agent. |
| `dme_sync/` | Gates, sandbox, planning and publishing code. |
| `agent/` | The pinned Claude Code (`package.json` and `package-lock.json`) and the hash-pinned formatters (`requirements-format.txt`). |
| `tests/` | Tests of all of the above. The `pr-check` job runs them. |

## What the workflow does

- **On a pull request** that touches these tools, the workflow, a file the
  agent may edit, or a file the gates and tests read or build (see `paths:` in
  the workflow), the `pr-check` job runs. It fails on drift that the PR
  introduces or on a mapping that no longer parses, and it runs `tests/`.
- **Every Monday at 09:23 UTC, and on dispatch,** the `check` job compares DME
  with the mapping. Drift is a DME metric the mapping does not list, a row
  whose RDC field is gone, or a row for a metric DME dropped. An AI agent
  handles up to 8 drifted metrics in a sandbox. For each one it maps the metric
  to an existing field, implements a new field (with code and a unit test),
  records why the metric stays missing, or removes the row of a dropped metric.
- Trusted gates check the agent's change (see the next section). If the change
  passes, the workflow opens a **draft PR** from `systems-assistant[bot]`. If
  there is nothing to publish, it opens or updates **one tracking issue** per
  base branch (label `rdc-dme-sync`) that says why.
- When no drift is left, the tracking issue is closed.
- A run is red when it ends without a PR, a held patch or a skip; the tracking
  issue says why. A run that ends in `gateway_error`, `sandbox_error` or
  `agent_failed` sets no skip rule, so the next run tries again.
- The agent does not run while one of these is true:
  - any bot PR for that base branch is open (`force` does not change this);
  - the newest bot PR closed without merging was for the same drift;
  - the tracking issue shows that the same drift failed the gates or found
    nothing, less than 28 days ago;
  - the tracking issue shows a held patch for the same drift, less than 14
    days ago.

  Use `force` to run anyway in the last three cases.

## What the agent may change

The agent can edit only these 11 existing files under `projects/rdc/`:

- `include/rdc/rdc.h`
- `common/rdc_field.data`
- `rdc_libs/rdc/src/RdcMetricFetcherImpl.cc`
- `rdc_libs/rdc/src/RdcSmiLib.cc`
- `rdc_libs/rdc_modules/rdc_rocp/RdcRocpBase.cc`
- `python_binding/rdc_bootstrap.py`
- `tools/dme_rdc_metric_mapping.json`
- `CHANGELOG.md`
- `tests/fake_amdsmi/fake_amdsmi.cc`
- `tests/fake_amdsmi/fake_values.inc`
- `tests/unit/test_field_values.cc`

The agent cannot do the following. A metric that needs one of them stays
`missing`, with a reason, for a person to handle:

- add new files;
- add new `#include`s;
- change a struct outside these files;
- change the build.

The gates run before anything is published:

| Gate | Checks |
|---|---|
| G1 | Only those files changed, and the change stays within the size limits. |
| G1b | Per-file content rules. For example, only enumerator rows inside `rdc_field_t`, and fake changes only inside `amdsmi_*` functions. No preprocessor lines, casts to pointers, file or process calls, state kept between calls (static locals, `thread_local`, atomics), or other risky tokens. Fake knobs that name files are refused. |
| G2 | The mapping keeps its style, and each reason is specific. |
| G3 | The sync check no longer reports the handled metrics. |
| G4 | No existing enumerator moves. New enumerators are appended and match `rdc_bootstrap.py`. |
| G5 | Each new field is described, served and wired like its reference field. Only new fields gain rows, profiler entries or list entries, and the fetcher names each new field in code. |
| G6 | The fake supports each newly called `amdsmi_get_*`, each new reading is asserted, and each new test reads its field. |
| G7 | Each changed source file compiles (a change to `fake_values.inc` or `rdc_field.data` compiles the files that include it). New code calls nothing new beyond `amdsmi_get_*` and a short allowlist, and no function gains a reference to file, process or network calls. |
| G8 | The CHANGELOG has one entry for the new fields. |
| G9 | The agent's summary matches the change. |
| G10 | The unit tests pass, each new test runs (it may not skip or disable itself) and passes on its own, and each new test fails against the unchanged fetcher. |
| G11 | Every existing field reads the same with the base fetcher and fake as with the changed ones: on 4 and 8 GPUs, on 2 GPUs of 4 partitions and with failing GPU metrics, one entity past the last included, one at a time and in a bulk fetch. A value that changes between two base runs (a counter) must keep one of their statuses and stay within their range. |

The compile and test gates (G4, G7, G10, G11) run only after the file checks
pass, and G10 and G11 only after G4 and G7 pass. G3 always runs. The publish job runs the file checks (G1, G1b, G2, G5, G6, G8, G9) again
on the patch before it commits it; the compile and test gates ran in the agent
job on the same trees.

These checks are heuristics, not a sandbox. Review a bot PR as untrusted code.

The agent job runs in a container capped at 32 GB of memory and 8192
processes. The runner's network is not restricted: code the gates compile and
run could reach what the runner reaches if it got past G1b and G7.

## Running it

```sh
# Dry run: the agent and the gates run, nothing is written to the repository.
gh workflow run rdc-dme-sync-check.yml --ref develop -f dry_run=true

# Handle exactly these DME metrics (at most 8).
gh workflow run rdc-dme-sync-check.yml --ref develop -f metrics=GPU_A,GPU_B

# Publish the patch of an earlier dry or held run, after reading it in that
# run's artifact. Use the 16 hex characters the run printed. The run must be
# on the same branch and use the same workflow and tools files.
gh workflow run rdc-dme-sync-check.yml --ref develop \
  -f publish_run_id=<run id> -f publish_patch_sha=<16 hex>
```

Inputs:

| Input | Meaning |
|---|---|
| `metrics` | Comma-separated DME metric names to handle. |
| `dry_run` | Write nothing to the repository. |
| `model` | `Claude-Opus-5-5` (default), `Claude-Opus-5` or `Claude-Sonnet-5-5`. |
| `force` | Run even when a skip rule applies. |
| `base` | `run-ref` targets the branch you dispatch from. It is accepted only from `users/<name>/rdc-dme-sync-sandbox-<slug>` branches, for testing. |
| `publish_run_id`, `publish_patch_sha` | Publish an earlier run's patch, as shown above. |

To stop the workflow, disable it: `gh workflow disable rdc-dme-sync-check.yml`
(or Actions > RDC-DME Metric Sync Check > Disable workflow). Held mode stops
PRs, not the agent.

### Outcomes

| Outcome | Meaning | What to do |
|---|---|---|
| `pr` | A draft PR opened. | Review it (see below). |
| `held` | The patch passed and waits for a person. | Read the patch in the run's artifact, then publish it as shown above. |
| `all_missing` | Every metric stays `missing` or `skipped`; nothing to publish. | Read the reasons in the tracking issue. |
| `gates_failed` | The change failed the gates in all three rounds. | The tracking issue lists the last errors. |
| `gateway_error` | The gateway refused or did not answer. | Check the key and `RDC_DME_SYNC_GATEWAY_URL`. |
| `sandbox_error` | The job could not set up its sandbox or its trees: the self-test found something the agent users could change or read, or the base's tests do not build. | The run's notes name it; fix the runner or the tools. |
| `agent_failed` | The CLI or the driver failed. | Read the agent job's log. |
| `skipped` | A skip rule applied, or a bot PR opened meanwhile. | Nothing, or rerun with `force`. |

Each run keeps the sync report for 7 days, and the plan and the agent result
(summary, patch) for 14 days, as artifacts.

To check the gates on two trees locally (as the current user, without the
sandbox), for example to reproduce a `gates_failed` run from its artifact:

```sh
python3 projects/rdc/tools/dme_rdc_sync_agent.py validate --base <base tree> \
  --head <edited tree> --metrics GPU_A --summary agent.json --scratch /tmp/gates
```

## Configuration

| Name | Kind | Use |
|---|---|---|
| `LSTT_GITHUB_AGENTS` | secret | The LLM gateway key. Only the proxy-start step reads it. The agent never sees it. |
| `APP_ID`, `APP_PRIVATE_KEY` | secrets | The app that opens the PR. Its token is minted with pull-requests write only. |
| `RDC_DME_SYNC_AUTO_PUBLISH` | variable | Unset: the workflow opens draft PRs itself. `false` = held mode: it opens no PR, and the tracking issue gives the `publish_run_id` command for a person to run after reading the patch. A run of another branch against develop is always held. |
| `RDC_DME_SYNC_MODEL` | variable | Model for scheduled runs. |
| `RDC_DME_SYNC_RUNNER` | variable | Runner label for the agent job (default `lstt-ci-runner`, which can reach the gateway). |
| `RDC_DME_SYNC_GATEWAY_URL` | variable | Gateway URL (https, `*.amd.com`, port 443). |
| `RDC_DME_SYNC_REVIEWERS` | variable | Up to 5 users to request a review from on each PR. |
| `RDC_DOCKER_IMAGE` | variable | Job container (default: the RDC CI image, pinned by digest). |

Before the first run: set the three secrets; install the app on the repository
with pull-requests write; check that `RDC_DME_SYNC_RUNNER` runners can reach
the gateway; check that the `rdc-dme-sync` label exists (the PRs and the
tracking issue carry it).

Cost per run is bounded by 3 rounds, 600 gateway requests (250 per round) and
150 minutes; the 60 USD cap applies only when the CLI can price the model.
In testing, runs that reached the agent cost 1.70 to 9.11 USD. Over time the
bound is the weekly schedule plus dispatches, so set a spend limit on the
gateway key.

## How the agent job is confined

- The job runs in the RDC CI container.
- The gateway key goes only to a local proxy. The proxy runs as root with an
  empty environment and adds the key to each request. It forwards only the two
  message endpoints, only for the chosen model and Haiku, and only while the
  current round's token matches. It caps the number of requests, the bytes, the
  number of concurrent calls and its own lifetime.
- The agent (Claude Code with Read, Glob, Grep, and Edit on the 11 files) runs
  as `rdcagent` (uid 61420). Compiles and tests run as `rdcgate` (uid 61421).
  Both have no capabilities and no supplementary groups.
- A self-test proves that neither user can do any of these: read the proxy's
  environment, read the token or the proxy's state, reach the Docker socket,
  or write the runner's command files and the job's work directories.
- Every process of those users has limits: 512 processes, 256 MB per file,
  CPU time, and 8 GB of memory for gate steps. The process limit counts per
  uid on the host, so other containers on the runner that use those uids share
  it.
- Files come back from the agent only through checks that do not follow links,
  and only the 11 files.
- A run has at most 3 rounds. The agent job stops itself after 150 minutes; the
  job's own limit is 170 minutes. The cost cap is 60 USD per run. That cap is
  nominal if the CLI cannot price the gateway's models; the job summary says so.
- If the agent job is cancelled or hits the hard timeout, nothing is published.

## Reviewing a bot PR

1. Read the added code as untrusted. In particular, check the new tests and
   the fake changes.
2. Check each mapping decision against DME's source: meaning, unit, and XCC or
   device scope.
3. Wait for RDC CI to pass, then mark the PR ready. The workflow never marks
   PRs ready, approves or merges them.

The RDC code owners (`/projects/rdc/` in `.github/CODEOWNERS`) review bot PRs
like any other RDC change.

## Maintenance

- **Raising the Claude Code pin:**
  1. Update the version in `agent/package.json`.
  2. Run `npm install --package-lock-only --ignore-scripts` in `agent/`.
  3. Check that the CLI still has every flag the driver uses (`--bare`,
     `--tools`, `--allowedTools`, `--permission-mode dontAsk`,
     `--setting-sources`, `--add-dir`, `--resume`).
  4. Run a dry run.
- **Raising a formatter:** change `.pre-commit-config.yaml` and
  `agent/requirements-format.txt` together, with the new wheel's sha256. A
  test checks that the two agree.
- **Rotating the key:** update the `LSTT_GITHUB_AGENTS` secret. Nothing else
  stores it.
- **Changing the app:** update `BOT` in `dme_sync/plan.py`, or the skip rules
  no longer see the bot's PRs.
- **Changing the unit-test build** (a new source file for
  `tests/unit/test_field_values.cc`): update `_build_unit_tests` in
  `dme_sync/runner.py`, or every run stops with `sandbox_error` ("the
  field-value tests do not build on the base").
- **Runner offline:** the agent job waits in the queue. A newer run can
  replace a pending one; the next scheduled run picks the drift up again.
- **After a change to the workflow or tools merges:** run
  `gh workflow run rdc-dme-sync-check.yml --ref develop -f dry_run=true`.

## Residual risks

- **Anyone with write access to the repository** can read its secrets from a
  branch workflow. That includes `LSTT_GITHUB_AGENTS` and `APP_PRIVATE_KEY`.
  The app's key can mint a token that bypasses develop's rules. An environment
  limited to develop would close this.
- **A scheduled PR runs agent-written code in RDC CI** before a person reads
  it. Those jobs run as root on `lstt-ci-runner`, with the Docker socket, and
  TheRock CI also compiles the PR. The gates above are the boundary. They do
  not stop address arithmetic or memory bugs in new code. Code that gets past
  them gets the runner: the gateway key while an agent job runs there, and
  every other secret that runner holds.

  Held mode (`RDC_DME_SYNC_AUTO_PUBLISH=false`) closes this: every PR then
  goes through a person who reads the patch first. Other mitigations: a
  gateway-side spend limit, and rotating the key.
- **The agent users can reach the network** inside AMD. The proxy's caps bound
  how much they can use the gateway.
