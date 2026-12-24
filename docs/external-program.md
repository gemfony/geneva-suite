# An external program as the optimization problem

Geneva can optimize a problem whose evaluation is done by a program of your own -- a script, a
simulation, a chain of tools -- without any C++. The module `GExternalEvaluatorIndividual`, shipped and
installed with Geneva, hands every evaluation to that program and exchanges JSON documents with it. This
page is the one description of that exchange.

## Running it

```bash
# in a working directory of your own: write the configuration files with their defaults
geneva-optimize --individual GExternalEvaluatorIndividual --update_configs
# name your program in ./config/GExternalEvaluatorIndividual.json, key "program_name"
geneva-optimize --individual GExternalEvaluatorIndividual -a ea
```

`geneva-optimize` is installed in `<prefix>/bin`. A plain name given to `--individual` names a module
shipped with Geneva (it lies beside the libraries); a path names a module of your own. Every algorithm
(`-a`), consumer (`-c`, `--client`) and option of a Geneva program applies; `--help` lists them. A program
of your own can use the same individual compiled in, as example external-evaluator
(`libs/geneva/examples/02-problems/external-evaluator`) does; it also calls `--archive` at the end,
which `geneva-optimize` does not.

The keys of `./config/GExternalEvaluatorIndividual.json` that concern the program:

| Key | Meaning |
|---|---|
| `program_name` | the program (a path; it is started directly, without a shell) |
| `custom_options` | words placed before every call's arguments, split at whitespace (no shell, no quoting); `null` for none |
| `init_values` | `random`, `min` or `max`: passed to `--setup` as `--initvalues`; the start when the setup does not say |
| `parameter_file` | the name (without `.json`) of the parameter file of an evaluation |
| `evaluation_time_limit` | seconds after which an evaluation is ended and counts as failed; 0: none |
| `end_on_stop_request` | `true` (the default): a stop request ends a running evaluation program, which counts as failed -- a batch system's warning (SIGUSR1, SIGHUP) ends running evaluations so that the run stops in time, and a client at the end of a run stops its program; `false`: a running program is waited for |
| `output_silence_limit` | seconds without a new line of output (standard output or error) after which an evaluation is ended and counts as failed; 0: none. The program must flush each line it writes (output to a file is block-buffered) |
| `remove_exec_temporaries` | `false` keeps each run directory, with the program's output, for debugging |

## The calls

The program is called with one step at a time, after the words of `custom_options`. Each argument
reaches it as one argument; file names are absolute.

| Call | When | The program |
|---|---|---|
| `--init` | once, before the setup | prepares whatever it needs |
| `--setup --output=FILE --initvalues=random\|min\|max` | once, after `--init` | writes the setup document to FILE |
| `--evaluate --input=FILE --output=FILE` | for every evaluation | reads one candidate, writes its results |
| `--archive --input=FILE` | at the end, only from a program that calls `GExternalEvaluatorIndividual::archive()` | receives the best candidates |
| `--finalize` | once, at the end | cleans up |

A call that exits with a status other than 0 fails: a failed `--init` or `--setup` ends the start, a
failed evaluation gives the candidate the worst fitness and marks it as failed (its message names the
command, how the program ended and the last lines of its output), a failed `--finalize` is logged.

`--setup`, `--evaluate` and `--archive` exchange their files in a run directory of their own,
`<program>-<UUID>` in the working directory, removed afterwards. The program itself runs in the working
directory of the optimizer, so it can read files relative to it. Evaluations may run at the same time (one
process each). A program that is ended by the time limit gets SIGTERM and, 10 s later, SIGKILL; a program
that starts further programs passes the signal on to them or replaces itself with `exec`.

## The setup document (program -> Geneva)

```json
{
  "dataType": "setup_data",
  "run_id": "0",
  "n_individuals": 1,
  "individuals": [ {
    "nVars": 2,
    "n_results": 1,
    "vars": [
      { "name": "x0", "type": "double", "values": [1.0],
        "lowerBoundary": -5.0, "upperBoundary": 5.0, "initRandom": true },
      { "name": "x1", "type": "double", "values": [1.0],
        "lowerBoundary": -5.0, "upperBoundary": 5.0, "initRandom": true }
    ]
  } ]
}
```

- `n_individuals` is 1. `run_id` (a string) is passed back in every later document.
- `nVars` is the number of entries of `vars`; a setup whose two differ is refused.
- `n_results` is the number of results every evaluation returns (more than one: several criteria).
- Each variable is a floating-point parameter between `lowerBoundary` and `upperBoundary`, starting at
  `values[0]`. Its `type` is `"double"`, the only type, as in the parameter document. A
  variable whose two bounds are equal is kept at its start value.
- `initRandom` (optional): the variables start at random values within their bounds. All variables
  start alike; without the key, `init_values` decides (`random`). `name` is not read.

## The parameter document (Geneva -> program, `--evaluate`)

```json
{
  "dataType": "run_parameters",
  "run_id": "0",
  "n_individuals": 1,
  "individuals": [ {
    "nVars": 2,
    "vars": [ { "value": 0.42, "type": "double" }, { "value": -1.7, "type": "double" } ],
    "n_results": 1
  } ]
}
```

The values of `vars` are in the order of the setup's variables.

## The result document (program -> Geneva, `--evaluate`)

```json
{
  "dataType": "run_results",
  "run_id": "0",
  "n_individuals": 1,
  "individuals": [ {
    "isValid": true,
    "n_results": 1,
    "results": [ { "rawResult": 0.1813 } ]
  } ]
}
```

- `n_individuals` and the entries of `individuals` are those of the parameter document, in its
  order; `n_results` equals the setup's.
- `rawResult` is the fitness of each criterion, one entry of `results` per criterion.
- `isValid: false` marks a candidate the program could not evaluate: it gets the worst fitness, and no
  `results` are read. This is the clean way to say so.
- A `rawResult` of `NaN` (no JSON, but what Python's `json.dump` writes for `float('nan')`) is an
  evaluation error of its candidate alone, as in an `evaluate()` in C++. So is the best value
  possible, which no other candidate could replace: when minimizing `-Infinity` and the lowest
  double, when maximizing `Infinity` and the largest double. The infinity of the worst side
  (`Infinity` when minimizing) is a result like any other.
- A missing or malformed result file after an exit with 0 is an error naming the command.

The archive document (`--archive`) has `"dataType": "archive_data"` and one entry in `individuals`
per best candidate, with its values in `vars` and its results in `results`.

## A whole batch in one call

The batch consumer's backend `program` (`--consumer batch`, `"backend": "program"` in
`config/GBatchConsumer.json`) calls the same program with `--evaluate` once for a whole batch of
candidates, and the individual above evaluates its one candidate through the same code: the parameter
document then carries one entry in `individuals` per candidate (`n_individuals` the size of the batch),
and the result document answers each in the same order. `isValid: false` fails its candidate alone; a
failed call fails the whole batch. The backend's keys `program_name`, `custom_options`,
`evaluation_time_limit`, `output_silence_limit`, `end_on_stop_request` and `remove_exec_temporaries` are in
`config/GProgramBackend.json` and mean
what they mean above. When the problem has constants, they reach the program as one more file of raw
bytes, `--constants=FILE`.

## A minimal program

`libs/geneva/apps/geneva-optimize/minimal-evaluator.py` is a complete evaluator in a dozen lines of
Python: a parabola in two variables. The test `GenevaOptimizeExternalProgram` runs it with
`geneva-optimize`. `libs/geneva/examples/02-problems/external-evaluator/evaluator/evaluator.py` is a
longer one that handles every call and its options.
