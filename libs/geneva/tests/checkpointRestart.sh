#!/bin/sh
# Usage: checkpointRestart.sh limit|kill|HUP|USR1|leave <limit> [+]<mnemonic> json|binary|json,binary
#            <oa-config> <checkpoint-dir> [<config-dir>] -- <command> [arguments...]
#
# A batch job that is started again from its last checkpoint. <command> is the job: a program, or an
# MPI job (the launcher with its program and arguments); it runs the algorithm <mnemonic> (-a), whose
# configuration file is <oa-config> (config/<class_name>.json of the algorithm), and writes its
# checkpoints to <checkpoint-dir>, both relative to a run directory that this script creates below
# the current one. A <config-dir> is copied there first, as config/ (for ranks that share the run
# directory and would otherwise create the same files at the same time). The script writes the
# configuration of the algorithm before each job (the job's iteration limit, a checkpoint every
# iteration in the format json or binary, no stall limit, a small population) and runs two jobs.
# "+<mnemonic>" runs the program's default algorithm instead (no -a), with the configuration file of
# <mnemonic> -- for a program that builds its algorithm from it itself:
#
#   limit: job 1 ends by its iteration limit <limit>; job 2 starts from its newest checkpoint (the
#          final one) with the limit <limit> + 2.
#   kill:  job 1 has no reachable limit and is killed (SIGKILL to the launcher, then to what is left
#          of the job, as a batch system does) once it has written a checkpoint; job 2 starts from
#          the newest checkpoint, with a limit of that checkpoint's iteration + <limit>.
#   HUP, USR1: job 1 has no reachable limit and gets this signal once it has written a
#          checkpoint, as a batch system warns a job before it ends it. It must end with 0, report
#          the stop request and leave a final checkpoint of its last iteration; job 2 starts from
#          it, as after kill.
#   leave: job 1, an MPI job, has no reachable limit, but its clients leave after two seconds
#          (--max_client_duration), and no rank can join it. It must end by itself with 0, say why and
#          leave a final checkpoint of its last iteration; job 2, whose clients stay, starts from it,
#          as after kill.
#
# Job 2 must end with 0, start at the iteration after the checkpoint's and run on to its own limit.
# Its best result must not be worse than the checkpoint's (minimisation) already in its first
# iteration: a job 2 that started from scratch, or lost the best result the checkpoint holds, is worse
# there. With json,binary the test runs once per format. Every line of the verdict starts with OK: or
# FAIL:. The run directory is removed when the test passes.
mode=$1; limit=$2; given_mnemonic=$3; mnemonic=$3; formats=$4; oa_config=$5; cp_dir=$6
case $mnemonic in +*) mnemonic=${mnemonic#+}; algorithm= ;; *) algorithm="-a $mnemonic" ;; esac
case $formats in
json) ser_mode=JSON ;;
binary) ser_mode=BINARY ;;
json,binary) shift 4
    for format in json binary; do
        echo "OK: checkpoints in the format $format"
        "$0" "$mode" "$limit" "$given_mnemonic" "$format" "$@" || exit $?
    done
    exit 0 ;;
esac
shift 6
config_dir=
if [ "$1" != "--" ]; then config_dir=$1; shift; fi
case $mode in limit|kill|HUP|USR1|leave) ;; *) set -- usage ;; esac
[ -n "$ser_mode" ] && [ "$1" = "--" ] && [ $# -gt 1 ] || {
    echo "FAIL: usage: $0 limit|kill|HUP|USR1|leave <limit> [+]<mnemonic> json|binary|json,binary <oa-config> <checkpoint-dir> [<config-dir>] -- <command>"
    exit 2
}
shift

run=$(mktemp -d "$PWD/run-XXXXXX") || exit 2
cd "$run" || exit 2
fail() { echo "FAIL: $*"; echo "FAIL: the files of the run are in $run"; exit 1; }

[ -z "$config_dir" ] || cp -r "$config_dir" config || exit 2
# A small population, where the algorithm has one (a short run); the others keep their defaults
case $mnemonic in
ea|sa) population='"population": { "size": { "value": 8 }, "n_parents": { "value": 2 } },' ;;
swarm) population='"neighborhoods": { "count": { "value": 2 }, "members": { "value": 4 } },' ;;
spso2011) population='"swarm_size": { "value": 8 },' ;;
ps) population='"population": { "size": { "value": 8 } },' ;;
*) population= ;;
esac
mkdir -p "$(dirname "$oa_config")"
# The configuration of the algorithm, with the iteration limit $1 of the next job
write_oa_config() {
    cat > "$oa_config" <<JSON
{
  $population
  "max_iterations": { "value": $1 },
  "max_stall_iterations": { "value": 0 },
  "checkpoint": { "interval": { "value": 1 }, "format": { "value": "$ser_mode" } }
}
JSON
}

# The lines in which a job reported its iterations: "<iteration>: <best> // best past: <best so far>",
# or without the part from "//" on; a best is a number or "(<raw>, <transformed>)". Only the lines of the run
# count: afterwards the program may list the best parameters, as "0: 1.5"
reports() {
    sed -n '/^Starting an optimization run/,/^End of optimization reached/p' "$1" |
        grep -E '^[0-9]+: \(?[-+.0-9einf]+(, [-+.0-9einf]+\))?( // best past: .*)?$'
}
iterations() { reports "$1" | cut -d: -f1; }
# The best transformed fitness so far that a job reported in its first iteration: the line's last number
first_best_past() { reports "$1" | head -n 1 | sed -e 's/)$//' -e 's/.* //'; }
# The checkpoint files of a directory, without the temporary files of a write that was cut off
checkpoints() { ls "$1" 2>/dev/null | grep '^checkpoint-'; }
# The iteration a checkpoint of the format json holds, and the iteration and best fitness in its name
# ("checkpoint-<mnemonic>-<iteration>|final-<fitness>-<base name>")
cp_content_iteration() { grep -o '"iteration_":[0-9]*' "$1" | cut -d: -f2; }
cp_name_iteration() { basename "$1" | cut -d- -f3; }
cp_fitness() { basename "$1" | sed -e 's/^checkpoint-[^-]*-[^-]*-//' -e 's/-[^-]*$//'; }

# --- job 1
if [ "$mode" = limit ]; then
    write_oa_config "$limit"
    timeout -k 10 60 "$@" $algorithm > job1.log 2>&1 || fail "job 1 ended with $?"
elif [ "$mode" = leave ]; then
    write_oa_config 1000000
    timeout -k 10 60 "$@" $algorithm --max_client_duration 2 > job1.log 2>&1 || fail "job 1 ended with $?"
    grep -q 'The last client of this job has ended' job1.log || fail "job 1 did not say why it ended"
    checkpoints "$cp_dir" | grep -q -e '-final-' || fail "job 1 left no final checkpoint"
elif [ "$mode" != kill ]; then
    write_oa_config 1000000
    timeout -k 10 60 sh -c 'echo $$ > launcher.pid; exec "$@"' sh "$@" $algorithm > job1.log 2>&1 &
    job1=$!
    trap '[ -s launcher.pid ] && kill -KILL "$(cat launcher.pid)" 2>/dev/null' EXIT INT TERM
    i=0; while [ -z "$(checkpoints "$cp_dir")" ] && [ $i -lt 300 ]; do sleep 0.1; i=$((i+1)); done
    [ -n "$(checkpoints "$cp_dir")" ] || fail "job 1 wrote no checkpoint within 30 s"
    kill -"$mode" "$(cat launcher.pid)"
    wait "$job1"; code=$?
    trap - EXIT INT TERM
    [ "$code" = 0 ] || fail "job 1 ended with $code after SIG$mode"
    grep -q 'because a stop was requested' job1.log || fail "job 1 did not report the stop request"
    checkpoints "$cp_dir" | grep -q -e '-final-' || fail "job 1 left no final checkpoint"
else
    # A session of its own, so that the job can be ended as a whole; its launcher's pid from inside
    write_oa_config 1000000
    setsid sh -c 'echo $$ > launcher.pid; exec "$@"' sh "$@" $algorithm > job1.log 2>&1 &
    end_job1() {
        [ -s launcher.pid ] || return 0
        kill -KILL "$(cat launcher.pid)" 2>/dev/null
        left=$(ps -o pid= -s "$(cat launcher.pid)")
        [ -n "$left" ] && kill -KILL $left 2>/dev/null
        i=0; while [ -n "$(ps -o pid= -s "$(cat launcher.pid)")" ] && [ $i -lt 200 ]; do sleep 0.1; i=$((i+1)); done
        [ -z "$(ps -o pid= -s "$(cat launcher.pid)")" ] || fail "job 1 is still there 20 s after its end"
        rm -f launcher.pid
    }
    trap 'end_job1' EXIT INT TERM
    i=0; while [ -z "$(checkpoints "$cp_dir")" ] && [ $i -lt 300 ]; do sleep 0.1; i=$((i+1)); done
    [ -n "$(checkpoints "$cp_dir")" ] || fail "job 1 wrote no checkpoint within 30 s"
    sleep 0.3
    end_job1
    trap - EXIT INT TERM
fi

# --- the newest checkpoint of job 1, moved aside so that job 2 writes its own beside nothing else
newest=$(checkpoints "$cp_dir" | grep -e '-final-' | head -n 1)
[ -n "$newest" ] || newest=$(checkpoints "$cp_dir" | sort -t- -k3,3n | tail -n 1)
[ -n "$newest" ] || fail "job 1 left no checkpoint"
mkdir job1-checkpoints && mv "$cp_dir/$newest" job1-checkpoints/ || exit 2
checkpoint=$PWD/job1-checkpoints/$newest
# The iteration of the checkpoint: from its content (json), else from its name, else -- a final
# checkpoint in the format binary -- the last one job 1 reported
if [ "$ser_mode" = JSON ]; then
    from=$(cp_content_iteration "$checkpoint")
    [ -n "$from" ] || fail "the checkpoint $newest cannot be read (no iteration in it)"
    [ "$(cp_name_iteration "$checkpoint")" = final ] || [ "$(cp_name_iteration "$checkpoint")" = "$from" ] ||
        fail "the checkpoint $newest holds iteration $from"
elif [ "$(cp_name_iteration "$checkpoint")" != final ]; then
    from=$(cp_name_iteration "$checkpoint")
else
    from=$(iterations job1.log | tail -n 1)
fi
if [ "$mode" = limit ]; then
    [ "$(iterations job1.log | tail -n 1)" = "$((limit - 1))" ] || fail "job 1 did not run to its limit"
    [ "$from" = "$((limit - 1))" ] || fail "the final checkpoint holds iteration $from, not $((limit - 1))"
    limit2=$((limit + 2))
else
    [ "$mode" = kill ] || [ "$from" = "$(iterations job1.log | tail -n 1)" ] ||
        fail "the final checkpoint holds iteration $from, not job 1's last"
    limit2=$((from + limit))
fi
echo "OK: job 1 left $newest (iteration $from)"

# --- job 2
write_oa_config "$limit2"
timeout -k 10 60 "$@" $algorithm --checkpoint "$checkpoint" > job2.log 2>&1 || fail "job 2 ended with $?"
first=$(iterations job2.log | head -n 1); last=$(iterations job2.log | tail -n 1)
[ "$first" = "$((from + 1))" ] || fail "job 2 started at iteration $first, not $((from + 1))"
[ "$last" = "$((limit2 - 1))" ] || fail "job 2 ended at iteration $last, not $((limit2 - 1))"
final2=$(checkpoints "$cp_dir" | grep -e '-final-' | head -n 1)
[ -n "$final2" ] || fail "job 2 wrote no final checkpoint"
cp_best=$(cp_fitness "$checkpoint"); best1=$(first_best_past job2.log); best2=$(cp_fitness "$final2")
[ -n "$cp_best" ] && [ -n "$best1" ] && [ -n "$best2" ] ||
    fail "a best result cannot be read (checkpoint: '$cp_best', job 2: '$best1' first, '$best2' last)"
# Not worse, allowing for the six digits of the reported value
not_worse() { awk -v a="$1" -v b="$2" 'BEGIN { d = b < 0 ? -b : b; exit !(a + 0 <= b + 1e-5 * d + 1e-300) }'; }
not_worse "$best1" "$cp_best" ||
    fail "job 2's best in its first iteration, $best1, is worse than the checkpoint's $cp_best"
not_worse "$best2" "$cp_best" || fail "job 2's best $best2 is worse than the checkpoint's $cp_best"
echo "OK: job 2 ran iterations $first to $last; best $best1 first, $best2 last (checkpoint: $cp_best)"
cd .. && rm -r "$run"
