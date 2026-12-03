# CI queue policy

- Status: **ACTIVE — operating policy. No code, no workflow change.**
- Scope: every pull request in this repository whose Actions run has no job
  assigned.
- Owner: repository maintainers.
- Evidence: the 154-run sample measured on 2026-11-29 (section 2).

> GitHub-hosted runners have left this repository's runs queued for tens of
> minutes with all ten jobs unassigned and no incident reported. Nothing in
> the repository causes it: there is no `concurrency:` group, the ten jobs are
> ordinary `ubuntu-latest`, `macos-latest` and `windows-latest` entries, and
> the repository has no self-hosted or larger runner. What was measured is a
> pool admission backlog on GitHub's side, so this policy cannot be "make the
> run start". It says how to classify the wait, what not to do to it, what to
> leave behind while it lasts, and when the recurrence stops being bad luck.

## 1. What counts as a platform stall

A run is **stalled** when all three hold at the fifteen-minute mark:

1. the run's status is `queued`, not `in_progress`;
2. every job in the run still has status `queued` and no `completedAt` — none
   has been picked up; and
3. no entry on [githubstatus.com](https://www.githubstatus.com) explains an
   Actions slowdown for the window the run has been waiting.

The second condition is what separates a stall from ordinary slowness. One job
waiting behind its matrix siblings while the others run is the scheduler
placing work; a run whose jobs start one at a time over forty minutes was
admitted in pieces, not stalled. The stalls measured here start the whole
matrix in one batch, minutes apart, which is why they read as admission
backlog rather than a per-job queue.

These are **not** stalls, and are not counted against the threshold in
section 6:

- a run waiting on an environment approval or a required reviewer;
- a run held by a `needs:` dependency that is still running;
- a job that has started and is slow — capacity was found and the work is
  slow;
- a run covered by a reported incident. It is still recorded (section 4),
  but under that section's incident exception: `recorded:` and the
  incident id, not `stalled:` and a classification. The incident is the
  answer; do not investigate it a second time.

Classify once, at the mark, from the run's own record:

    gh run view <run-id> --json status,createdAt
    gh run view <run-id> --json jobs \
      --jq '.jobs[] | "\(.name)\t\(.status)\t\(.completedAt)"'

Read the job `status` and `completedAt`, not `startedAt`: the API stamps
`startedAt` when a job enters the queue, so a job that no runner has touched
already carries the run's creation time and the field cannot tell waiting from
running. A completed job carries a real `completedAt`; a queued one carries
the zero time, `0001-01-01T00:00:00Z`.

A run still `queued`, with ten `queued` jobs and ten zero `completedAt` values
at fifteen minutes, is a platform stall. Nothing else needs to be checked to
apply this policy.

### 1.1 A wait this test does not describe

The test above is a test on a whole run. On 2026-11-30 a run showed the other
shape. On `f4aeeff`, nine of the ten jobs started between three and eight
seconds after creation (16:02:06–16:02:11Z) and finished by 16:05:04, while
`macos-latest Release` stayed `queued` from 16:02:03 to 19:00:37 — 178
minutes 34 seconds — and then ran in 69 seconds. The run's status was
`queued` for every one of those minutes, but condition 2 failed from the
moment the ninth job was picked up, so this policy calls the wait ordinary
slowness rather than a stall.

That is the test behaving as written, not failing. The nine siblings are what
separate a job queue entry from an unadmitted run, and section 1 says so on
purpose. It is still a wait none of the remedies reach. Section 3 forbids
acting on it either way, and section 5's local evidence has nothing left to
add once nine hosted legs are green. Section 6 counts section 1 stalls, so 178
minutes on one leg trips none of its thresholds. Section 8 is where it lands:
a job no runner has touched is the pool's capacity for that label, not
repository configuration, and the answer is the maintainer who owns the
setting.

Two things follow, and they are what this section is for. Such a wait is
recorded where it happened — the PR thread, with its wall time and the leg
that held it — and is never counted as a stall in section 6, because counting
one missing runner as a stall would escalate on evidence the sample does not
support. And the test itself is not widened to cover it: a run whose nine legs
finished says nothing about admission order, and the baseline in section 2 is
a statement about runs, not jobs.

### 1.2 A stall that ends in a cancellation

Section 1 says what a stall is while it is happening. On 2026-12-01 a
stalled run showed what one can end as. Run `46551380087` (main,
`29760bd`, created 01:11:50Z) held all three conditions for eight hours,
then did not clear: nine legs were admitted between 09:12:52 and 09:33:22,
while `macos-latest Release` was cancelled at 09:44:26 without ever being
assigned a runner — no runner name, no steps — so the run ended `failure`
and left `main` red. The cancelled job's check run states the cause: "The
job was not acquired by Runner of type hosted even after multiple
attempts", with a notice that capacity constraints can make macOS arm64
jobs queue longer.

Two terms carry this subsection. The ending is a **platform
cancellation**: a leg that was never executed and was withdrawn by the
scheduler, which is a third outcome beside admitted-and-green and
admitted-and-failed. And the classification does not move: the test is
applied once, at the fifteen-minute mark, to the run as it stands then,
and a run that met it stays a stall however it ends. Nothing is read
backwards from an ending — a run that closes with one cancelled leg and
nine green ones is not retroactively ordinary slowness in the sense of
section 1.1, because at the mark no job had been picked up.

A platform cancellation is not the cancellation section 3 forbids.
Nothing in this repository asked for it, it fell on a run that had
already finished, and it returned no capacity to anyone. It is also not
evidence about the commit: the leg never ran, so it grades nothing, and
the red check at the tip is a statement about the pool rather than about
the tree. Section 3.1 says what may be done about it.

## 2. The baseline this policy is written against

The sample is the 154 runs of this repository's workflow up to 2026-11-29.
Roughly four runs in five start in seconds — the median queue for a run that
starts promptly is 3 seconds. The rest are stalls of the shape in section 1:
29 runs, about 19% of the sample, waited more than ten minutes, and the worst
waited 201 minutes. Every one of them ran to completion once it started; none
was cancelled, failed on admission, or needed anything from the repository to
get moving.

Two facts from the sample shape the rules below. First, a stalled run is
stalled as a whole: the ten jobs are unassigned together and then start
together, so there is no "healthy subset" to grade and no partially useful run
to wait on. Second, the stalls do not follow a schedule, a branch or a change:
they appear across weeks, branches and package sizes, which is why section 6
counts them over a rolling window rather than looking for a trigger.

The 03:22–03:48 UTC Actions incident on 2026-11-29 sits outside every stall in
the sample. The stalls are therefore not the recorded incident wearing a
different hat, and a quiet status page does not make a stall a repository bug.

Two runs from 2026-11-30, the day after the sample closes, show both
shapes. Run
`46491203921` (main, `d371861`, created 2026-11-30T19:04:30Z) held all ten
jobs queued for 6 minutes 09 seconds, admitted eight of them in a 16-second
batch at 19:10:39–19:10:55 and the two `macos-latest` legs about five minutes
later, and finished at 19:17:04: 12 minutes 34 seconds end to end. That is
section 1's shape clearing before the fifteen-minute mark, and it is the
shallow end of the same range the 29 stalls in the sample occupy. Run
`46457145167` (`f4aeeff`, created 16:02:03Z) is the shape section 1.1
describes: nine legs green by 16:05:04 and one `macos-latest Release` leg
queued 178 minutes 34 seconds. Neither run is folded into the 154-run sample
or its percentages. They are recorded because they are the nearest
measurements to the state this policy ships in, and because together they show
one queue under two saturations rather than two problems.

Run `46531655067` (main, `2e2c556`, created 22:54:31Z) shows a third shape:
admission in pieces. Four jobs — `G0 pinned-tool gates`, `asan+ubsan`,
`windows-latest Release` and `format` — started over 16 minutes
(23:06:46–23:10:44), then nothing was admitted for the next 17, and the
remaining six arrived in ones and twos from 23:28:07 to 23:37:07. Every job
was quick once it had a runner, 11 to 150 seconds, and the run finished at
23:38:30 in 43 minutes 59 seconds. Section 1 does not reach this run either:
the ten jobs were never waiting together, and two of the first four had
completed before the gap began. Like the other two, it is not folded into
the 154-run sample or its percentages.

Run `46551380087` (main, `29760bd`, the merge of #38, created
2026-12-01T01:11:50Z) is the fourth shape, and the first one that did not
clear. All ten jobs were unassigned at 01:11:51 and the first admission was
`windows-latest Release` at 09:12:52, 8 hours 01 minute 02 seconds later.
The other eight followed between 09:16:48 and 09:33:22, each running 20 to
113 seconds. `macos-latest Release` never got a runner at all: its entry has
no runner name and no steps, and GitHub cancelled it at 09:44:26, 8 hours 32
minutes 35 seconds after creation, so the run ended `failure` at 09:44:27 in
8 hours 32 minutes 37 seconds with nine legs green. The job's check run says
why in two annotations: "The job was not acquired by Runner of type hosted
even after multiple attempts", and a notice that "capacity constraints" can
make macOS arm64 jobs queue longer.

For this policy it is a section 1 stall that ended differently. Until
09:12:52 the run met all three of section 1's conditions, across 8 hours
rather than the sample's 201-minute worst case, and section 3's answer was
still to leave it alone. The new part is the ending: the waiting leg was
cancelled by the platform, neither admitted nor failed, so `main` carries a
red run with no repository failure behind it. Nothing in section 5
reproduces that, and no remedy in section 3 reaches it, because the run was
finished before anything could have been done to it. It is not folded into
the 154-run sample or its percentages either.

Run `46725946794` (PR #42, `d0acc6d`, created 19:24:28Z) is the second
cancellation, and the first on a pull request rather than `main`. Nine legs
were admitted within four seconds and green by 19:26:58; `macos-latest Debug`
queued until 19:34:34 and then ran a minute. `macos-latest Release` never got
a runner and was cancelled at 19:39:31, 15 minutes 03 seconds after creation,
with the two annotations quoted above. The run ended `failure` at 19:39:32
with nine legs green. Section 3.1 was then applied to that one leg: the rerun
was admitted after 5 minutes 05 seconds and the run went green on attempt 2.

Run `46740466532` (main, `86f8e5c`, the merge of #42, created 20:41:08Z) is
the third, and the first with both `macos-latest` legs at once. Eight legs
were admitted within six seconds and green by 20:44:18; both `macos-latest`
legs never got a runner and were cancelled at 20:56:11, 15 minutes 03 seconds
after creation, with the same two annotations. The run ended `failure` at
20:56:12 with eight legs green and no repository failure behind it. Section
3.1 then reran the two cancelled legs: job records were created at 21:21:50,
both had runner names at 21:21:54, and after 51 and 78 seconds of work the run
went green at 21:23:13, which was `main`'s tip at the time.

Both cancellations ended 15 minutes 03 seconds after creation, against the 8
hours 32 minutes of `46551380087` and the sample's 201-minute worst case. The
two figures are equal, which is the only evidence so far that a cancelled leg
is ended by something on the host side rather than by capacity failing; the
record states the observation and does not name a mechanism. Neither run meets
the two-hour threshold in section 6: the longest wait either produced is the
15 minutes 03 seconds above, so no crossing of that threshold is claimed here.

Run `46780555287` (PR #44, `8302c56`, created 2026-12-02T00:38:08Z) begins
like every stall in the sample and does not become one. All ten jobs were
unassigned at creation and entered `queued` together at 00:38:09. The first
runner was assigned at 00:38:55, 47 seconds later, and the last leg was
admitted at 00:39:12, so the whole matrix was running within 64 seconds of
creation and green by 00:41:43: `success` on attempt 1, 3 minutes 35 seconds
end to end, nothing cancelled and no section 3.1 rerun.

It is the shallowest instance of this shape recorded in this section, under a
minute against the 6 minutes 09 seconds of `46491203921`, and the one that
settles what the start means. All ten jobs unassigned at creation is how this
workflow begins whether or not the pool is behind, because the ten are
dispatched together, so the state carries no information on its own. Section
1 tests at the fifteen-minute mark for that reason, and this run is the
measurement behind the caution: read at the first minute it would have been
a stall, and none of section 3 would have been needed. It is not folded into
the 154-run sample or its percentages.

Run `46782845569` (main, `3bab06d`, the merge of #44, created
2026-12-02T00:54:30Z) is the other start, and the shortest wait this section
records on a single leg. Nine jobs were admitted between 00:56:21 and
00:56:23 and green by 00:58:17. `macos-latest Debug` stayed `queued` from
00:54:31 to 01:06:37 — 12 minutes 06 seconds — and then ran in 39 seconds;
the run went green at 01:07:17, `success` on attempt 1 in 12 minutes 47
seconds. No leg was cancelled, so section 3.1 had nothing to rerun, and the
run never concluded `failure`.

By the test as written this is the shape section 1.1 describes rather than a
stall: condition 2 failed at 00:56:21, when `format` and `G0 pinned-tool
gates` became the first two jobs picked up. It is the same leg and the same
label as the two cancellations above — a `macos-latest` job with no runner
for twelve minutes — and the difference in outcome is the length of the
wait: 12 minutes 06 seconds cleared and ran, 15 minutes 03 seconds did not.
That is one pair of observations taken hours apart, and no mechanism is
drawn from it. What it settles is narrower: a single queued macOS leg at
this length is not grounds for a rerun, because this one ran and the run
finished green with no intervention.

Neither of those two starts is counted as a stall in section 6. The longest
wait either produced is the 12 minutes 06 seconds above, and the nine-leg
run does not meet section 1 at all.

Run `46794107944` (main, `23be55d`, the merge of #45, created
2026-12-02T02:19:07Z) is the third start, and the one where the test fires
and the wait still ends green. All ten jobs entered `queued` together at
02:19:08 carrying ten zero `completedAt` values, and all ten were still
queued at 02:34:07, the fifteen-minute mark, so by section 1 this was a
platform stall.

The run then cleared by itself. The first runner was assigned at 02:39:30,
20 minutes 23 seconds after creation, and the last leg was admitted five
seconds later; every leg finished green and the run ended `success` on
attempt 1 at 02:42:05, 22 minutes 58 seconds end to end.

What it settles is the case the two starts above leave open: a run that
meets section 1 at the mark can still clear on its own, and the test says
when to stop waiting on the repository rather than predicting how the wait
ends. Nothing in section 3 was needed — no cancellation, nothing for 3.1 to
rerun — and the run finished with all ten contexts green.

Unlike those two starts, this run does meet section 1, so section 6 counts
it as a stall. It is one stall of 20 minutes 23 seconds, under the two-hour
threshold, and the PR before it produced no stall, so none of section 6's
three thresholds trips.

Run `46797968344` (PR #46, `c4bbc83`, created 2026-12-02T02:49:38Z) is the
fourth start, and the longest wait in this section that still ended green.
All ten jobs were queued together at creation and still queued at the
fifteen-minute mark. `G0 pinned-tool gates` was then admitted on its own at
03:46:31, 56 minutes 53 seconds in, and the other nine were not admitted
until it had finished: `format` at 03:56:13 and the remaining eight between
03:56:26 and 03:56:28. Every leg was green, and the run ended `success` on
attempt 1 at 03:58:10, 1 hour 08 minutes 32 seconds after creation.

What it adds is the split. Unlike the cases above, this one did not clear in
one batch: a single leg was picked up at 03:46:31, ran to `success` at
03:49:10, and the other nine followed seven minutes later. The test is read
at the mark and does not depend on the pattern after it, so the
classification stands; what the case shows is that a run can meet section 1,
wait 56 minutes 53 seconds for a first runner, take the rest in pieces, and
still need nothing from the repository. It is also the run that carried the
two shorter waits above into the queue: its own was longer than either.

That makes it the second stall recorded from this day, after the 20 minutes
23 seconds on the merge of #45, and both are well short of the two hours in
section 6. Whether the consecutive-PR threshold now trips is a section 4
counting question, one episode per PR, and section 6's issue follows from
that count rather than from this record.

That makes three stalls from this day, one per PR: `46794107944` on the merge
of #45, `46797968344` on #46, and `46808275856` on #47, all three under the
two hours in section 6. On the record as kept the count stands at three, which
is section 6's first threshold, and the stalls fall on consecutive PRs, which
is its third; the episodes are in the section 4 comments on those three PRs,
and the issue section 6 asks for at either threshold is filed as #49.

Run `46971149686` (PR #50, `3576194`, created 2026-12-02T21:08:58Z) is the
day's last wait and the only one this section records under a reported
incident. All ten jobs were dispatched together at creation; the first
runner was assigned to `windows-latest Debug` at 21:14:37Z, 5 minutes
39 seconds in, and that leg finished at 21:15:49Z. The other nine were
admitted in ones and twos from 21:28:52, and `macos-latest Debug` did not
start until 22:09:04Z, 60 minutes 05 seconds after creation. It then ran
53 seconds, and the run went green at 22:09:58Z: `success` on attempt 1,
1 hour 01 minute end to end, nothing cancelled and no section 3.1 rerun.

The incident is `121bhnw0ptrb`, open on the window the run waited in, so
section 1's incident bullet applies: the incident is the answer for the
six minutes before the first runner and for the hour on the macOS leg,
and nothing here is a finding about the repository. Section 6 counts
neither the run nor the episode.

Section 1's test does not call this run a stall, and the record below
says so rather than claiming a classification the test refused.
Condition 2 failed at 21:15:49Z, when `windows-latest Debug` completed
and put the first real `completedAt` in the run, ten minutes before the
fifteen-minute mark; at 21:23:58Z one leg had been picked up and run
while the other nine waited, which is the shape condition 2 exists to
separate from a stall.
The block is written because the incident bullet asks for the run to be
recorded, not because the run passed the test, so its first line reads
`recorded` and its middle line names the incident where the template
names a classification. It is the episode's one comment, kept to the
section 4 form's three lines; the last line carries the first admission,
and the hour on the macOS leg is written above it rather than added as a
fourth line.

    recorded: https://github.com/kubeworkz/gmax/actions/runs/46971149686
    created 2026-12-02T21:08:58Z, incident 121bhnw0ptrb, no section 1 stall
    jobs started at 2026-12-02T21:14:37Z (waited 6 min)

## 3. Do not cancel, do not rerun, and do not push

**A stalled run is left alone until it starts.** Cancelling it and rerunning,
pushing an empty commit, or amending the tip to "retrigger" all do the same
thing: they put another run into the same backlog, and the new run waits just
as long. That was measured, not assumed — runs that were cancelled and
rerun waited the full 60-plus minutes a second time.

Cancelling a queued run is also unreliable. Run `46315572961` was cancelled
while queued and started anyway, 78 minutes after it was created. A cancel
that does not cancel costs a run without returning any capacity, and it leaves
the PR's check history with an abandoned attempt that a reviewer has to read
past.

**Do not push while it is stalled either.** A push does not queue behind the
waiting run; it opens a second run beside it, and the first one stays in the
backlog, because nothing cancels it and this section has just said not to try.
Holding the branch until the run starts is the only behaviour that costs
nothing: the commit is not lost, it is one `git push` away when a runner
arrives.

The failure is in this repository's own record. Three pushes to one docs
branch (`663217a`, `1117924`, `77bc919`) left three queued runs at once, and
none of them had started; two of the three grade heads that no longer exist,
so they cannot turn the PR green whatever they report. Three runs are not
three chances at a runner, they are three entries in the same queue, and the
check the PR actually needs is the newest one — which then waits behind its
own dead siblings.

**The queue is served oldest-first.** The full history available here — 160
runs of this workflow from 2026-11-23 to 2026-11-30, 1,543 admitted jobs —
puts every run's first admission in creation order: over all 11,935 pairs of
runs, no later-created run started before an earlier-created one, and no
later-created run finished while an older run still had jobs waiting to
start. The stalls illustrate that order rather than contradict it. The run
created at 23:59:31Z was admitted at 03:00:41Z, ahead of every newer run;
once it finished, the run created at 01:50:41Z began at 03:35:16Z while the
runs created at 02:15, 02:26 and 02:41 stayed wholly queued, and its
`asan+ubsan` job waited 104 minutes against `macos-latest Debug`'s 112.

Admission is ordered by run, not by job. With a peak of 19 jobs running at
once, a run's jobs start and finish out of sequence within its turn, and its
remaining jobs can start after the next run has already begun: 19 of the 154
hand-overs between runs overlapped. What never happened is one run jumping
the line. That is why a push during a stall is the worst move available —
the run it opens joins the back of the queue, and the tip's own run is
pushed further from a runner with every entry added ahead of it.

One observation cuts against reading that order as global. In the 04:08
batch the run opened by main's `03:40:37Z` push was admitted at 04:08:02,
ahead of the docs-branch tip created at `02:41:33Z`, which started at
04:09:24: a newer run on one ref ahead of an older run on another. That
pair is all it shows. A single batch does not settle the general rule,
and it cannot tell a per-ref queue apart from a global one that drains
several refs at once under saturation, so read the ordering as per
branch or ref until a batch with refs of different ages says otherwise.

The exception is a change the run would grade incorrectly: a broken build, a
check failing for a reason the review found. Push it, and record the run it
opens in the same comment (section 4) rather than pretending the branch did
not move.

The rule, in one line: **if the run is stalled, wait; if it is not stalled, do
not touch it, and do not push into the wait.** Every stalled run in the sample
started within 201 minutes, and most within 80. Nothing is gained by acting on
the queue and something is lost — a run, a check history, and the record in
section 4.

A run stalled past two hours changes none of this. That is not a reason to
cancel it or to push past it; it is a reason to escalate under section 6, and
the run stays where it is while the escalation happens. Once it has ended,
section 3.1 is the only change.

### 3.1 Rerunning the leg the platform cancelled

Section 3 forbids a rerun because rerunning a queued run adds another
entry to the queue the run is already in. Once the run has ended that
reason is gone, and exactly one rerun is allowed:

    gh run rerun <run-id> --failed

It is allowed only on a run whose leg was platform-cancelled under
section 1.2, and the conditions are what keep it from becoming the move
this section forbids. The run must be `completed`: no queued or
in-progress run is rerun, however long it has waited. The leg must carry
the runner-acquisition annotation with an empty step list and no runner
name; a leg that ran and failed is a real failure to investigate, and
rerunning that is the rerun this section means. The command is `--failed`,
so the one cancelled leg is queued again and the nine green ones are not.
The branch does not move, so no second run is opened beside the first.

What the rerun repairs is the record at the tip of `main`, not the
commit. A merge commit whose run ended in a platform cancellation carries
a red check with nothing wrong behind it, and this is the one repair that
does not hide that. Both outcomes are expected. If the leg is admitted it
runs and the run turns green as the run it already is. If it is not, the
tip stays red, the annotation is recorded (section 4) and the wait is
counted under section 6; the escalation is the answer then, not a second
rerun.

A red tip is a fact about the queue and is left readable. The next merge
or push to `main` opens its own run against a newer commit, and the
cancelled run stays red in the history where it belongs. The tip is
repaired by this rerun or superseded by that next run; it is never made
green by moving the tip to obtain a fresh run. That is the empty-commit
move of this section under another name, and it leaves the cancelled leg
in the history as it was.

## 4. Record the run when it is classified

At the fifteen-minute mark, post one comment on the PR. Three lines per run,
no more:

    stalled: <run url>
    created <ISO-8601 timestamp>, classified stalled at <ISO-8601 timestamp>
    jobs started at <ISO-8601 timestamp> (waited <N> min)

The one exception is a run recorded under a reported incident that fails
the section 1 test: its block keeps the three lines, but the first reads
`recorded:` where the template puts `stalled:`, and the middle line
carries the incident id where the classification would go, as the
`46971149686` block in section 2 does.

The last line is written when the run starts, in an edit to the same comment.
A comment starts no run and changes no check, which is why it is the place for
this and the PR body is not. A section 3.1 rerun is folded into that same
comment: its outcome goes on the last line, in the edit that closes the block,
so the rerun and the wait it repaired read as one record rather than two.

### 4.1 Several runs on one PR

A PR can end up with more than one run waiting, by accident or because
section 3's exception applied. Handle them in the one comment, not one comment
each:

- **one block per run, newest first**, each naming the head it grades. Two
  runs of the same PR are one stall episode; section 6 counts episodes per PR,
  not runs, or a single bad afternoon would read as three separate incidents;
- **only the newest can turn the PR green.** A run for a superseded head
  grades code nobody will merge, so it is recorded and then ignored — not
  waited on, not cancelled (section 3), and never cited as the check that is
  outstanding;
- **edit, do not repost.** The comment is the record of the episode; a second
  comment splits it into two logs that section 6 then has to add up by hand;
- **collapse what is settled.** Past three runs, reduce the oldest blocks to
  one line each — run URL, head, wait, `superseded` — and keep at most three
  full blocks. The comment stays readable and the count stays intact.

The point is the count. Section 6 escalates on stalls per rolling week, and a
stall that was never written down is a stall that cannot be counted; the next
investigation then starts from zero, as this one did.

## 5. Keep local evidence while the wait runs

A stall is not an idle period. Run the same checks locally that the workflow
would run, and put the results in the same comment:

- `cmake --build --preset debug -j 2`, then `ctest --preset debug` — the full
  suite, not a filter;
- `sh tools/check-format.sh` — the same script the `format` job runs, at the
  pinned clang-format 18.1.8;
- `sh tools/check-offline-build.sh debug` when the change touches the build;
- `python check-doc-drift.py` and `python test-doc-drift.py`;
- the G0 gate tests for the gates a change can move, if it can move one.

State what was run and how it ended, including anything that failed. The local
run is review evidence: it tells a reviewer the change is worth reading before
the hosted run lands, and it tells whoever picks up the PR later whether the
branch was green when it was parked. It is **not** gate evidence — branch
protection asks for the ten context names, and only the hosted run supplies
them.

## 6. When a stall stops being bad luck

A single stall is the platform being slow and needs nothing but the record in
section 4. The recurrence is a different question, and these are the
thresholds that turn it into one:

- **three stalls in any rolling seven days**, counted from the `stalled:`
  blocks in section 4's comments as one episode per PR (section 4.1), not
  one per run; or
- **one stall longer than two hours**; or
- **stalls on two consecutive PRs**, even if both cleared quickly.

At any of the three, open an issue titled `ci: platform queue stalls`, list
every recorded run URL with its wait, and settle the structural question there
rather than in a PR thread. What a PR does while that issue is open and the
queue has still not moved is section 7. The options, in the order this policy
prefers them:

1. **Wait, documented.** The default while the thresholds are unmet, because
   every measured stall cleared and no change to the repository was needed to
   clear it.
2. **Self-hosted runners for the Linux and Windows legs.** This takes eight of
   the ten jobs out of the hosted pool, which is the only structural fix, but
   the two `macos-latest` legs stay hosted and stay exposed, so it is a
   partial fix that adds runner maintenance. It is worth it only once the
   thresholds trip repeatedly, and it must be decided as a matrix change, not
   a temporary reroute.
3. **Fewer, larger jobs.** This reduces the number of admissions requested by
   a run; it does not shorten an admission once the run is behind the backlog,
   so it is hygiene, not a fix.

What is not a fix, and must not be used to answer a stall: cancel-and-rerun
(section 3), extra pushes, or dropping matrix legs to get the run through. A
matrix shortened to dodge the queue trades a ten-platform answer for a faster
one, and this repository does not make that trade.

## 7. When the escalation changes nothing

Section 6 escalates, and escalating does not move a queue. A PR can therefore
reach a state this policy has so far been silent about: the issue is open,
every rule in section 3 has been followed, and the merge is still blocked on
required contexts no runner has produced. The policy calls that state
**parked**: its section 4 comment lists the stalled runs, the escalation issue
names the PR, and nothing has been pushed since the last run was recorded.
Parking is recorded, not felt.

**A parked PR may:**

- stay open and reviewed — a reviewer reads a diff, not a check mark, and
  section 5's local evidence is there for exactly this;
- hold the work that follows it locally, ready to push when the queue moves,
  without opening a run for it;
- ask a maintainer to change the required-context set itself, once, on the
  issue, naming the set that replaces it. That is the only route that merges
  without the run, and it is a change to the gate rather than a waiver of it;
- be closed if the change is no longer wanted. Closing decides the change; it
  does not clear the queue.

**A parked PR may not:**

- merge on local evidence, or use an admin bypass where one exists. The
  contexts are the gate, and "the run is stuck" is not a failing to be waived
  past;
- act on the queue at all. Section 3 names cancelling, rerunning and
  retriggering by push; closing and reopening is the same act under a
  different label;
- shorten the matrix for itself: a protection change is a decision about every
  PR, which is what makes it reviewable.

Parked is not a shelf. The escalation issue owns the decision, and until it is
made the PR stays where it is rather than drifting into a quiet merge or a
quiet abandonment. Two costs are worth naming: a parked code PR pays for its
review again on the rebase, which is why section 3 binds hardest on the PRs
that matter, and enough parked PRs means the protection setting — not the
queue — is the broken part.

## 8. What this policy does not cover

Hosted-runner billing, organisation runner groups and concurrency limits are
maintainer-side settings, not repository configuration, and a stall that turns
out to be one of those is a support case rather than an entry here. The
stall classification in section 1 is what decides which of the two a wait is:
a run whose jobs are all unassigned and whose status page is quiet is this
policy's business, and everything else goes to the maintainer who owns the
setting.
