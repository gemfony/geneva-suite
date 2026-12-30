################################################################################
#
# This file is part of the Geneva library collection. The following license
# applies to this file:
#
# ------------------------------------------------------------------------------
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# ------------------------------------------------------------------------------
#
# Note that other files in the Geneva library collection may use a different
# license. Please see the licensing information in each file.
#
################################################################################
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
################################################################################
"""Lists the public surface of Geneva that a user's program and files name, from the build.

Driver of the target api-surface (--mode generate: writes the lists into docs/api-surface/) and
of the tests ApiSurfaceUnchanged and ApiSurfaceMembersUnchanged (--mode check: writes them into a
work directory of the build tree and fails on any difference from the tracked lists, printing the
difference and the command that accepts it). Each part is one sorted list, one entry per line:

  algorithms.txt       the mnemonic and name of each registered algorithm (geneva-optimize --help,
                       the text of -a)
  options.txt          each option of geneva-optimize --show_all, by section: short and long name
                       and whether it takes a value; a consumer's own section is compared only when
                       the consumer is built (its tracked lines are kept otherwise, as long as the
                       tree still has the consumer)
  keys.txt             each key path of each standard configuration file with its type, an
                       enumeration with its names (the files --update_configs writes, of which the
                       configuration reference is made)
  build-interface.txt  each function of the installed CMake modules with its arguments and keywords,
                       the package with the variables it sets, the targets it exports (that of a
                       consumer compared only when the consumer is built), the pkg-config files, the
                       program geneva-optimize, and each setting of the build driver's configuration file
                       (scripts/genevaConfig.gcfg, the template every build directory's .gcfg is
                       copied from)
  (the guide)          each C++ and CMake block of the guide, and each @code block of the class
                       comments, that --guide names is the marked region of a program of the tree,
                       which is built and run (compared, nothing written)
  members.txt          the public and protected members of the classes ENTRIES names (or those of
                       their members it names), with their signatures, their bases, and the names
                       of the members they inherit; the functions, enumerations and constants of
                       the namespaces it names (Doxygen's XML)
  genome-this.txt      every public and protected member that a class derived from GGenomeT sees on
                       this-> (those of its bases included), each with the class that declares it;
                       its number of lines may only fall (test GenomeThisMembersCapped)
  who-calls-what.md    members.txt and genome-this.txt grouped by the role of the user who calls
                       them (ROLES); the rule is written at the top of the page

What a list of names cannot show -- the behaviour behind an unchanged name -- is held by the tests
of that behaviour, not here.
"""

import argparse
import difflib
import json
import os
import pathlib
import re
import subprocess
import sys
import textwrap
import xml.etree.ElementTree as ElementTree

PAGE = "who-calls-what.md"
TIMEOUT = 120  # seconds for one run of a program; a run here takes about one


def run(cmd, cwd, env=None):
    """Runs a program of the build in @p cwd and returns its standard output."""
    result = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True,
                            timeout=TIMEOUT, check=False)
    if result.returncode != 0:
        sys.exit(f"api-surface: {' '.join(cmd)} failed (exit {result.returncode}):\n"
                 f"{result.stdout}{result.stderr}")
    return result.stdout


# -- Parts 1 and 2: geneva-optimize ---------------------------------------------------------------

OPTION = re.compile(r"^  (?:-(\w) \[ --([\w-]+) \]|--([\w-]+))(?: (arg|\[=arg\(=[^)]*\)\]))?")


def sections(text):
    """Splits a help text into {section title: [lines]}; a title is a line that does not start
    with a blank and ends with a colon (the usage line opens the general options)."""
    result, title = {}, None
    for line in text.splitlines():
        if line and not line[0].isspace() and line.endswith(":"):
            title = "General options" if line.startswith("Usage:") else re.sub(
                r" \(.*\)", "", line[:-1])
            result[title] = []
        elif title is not None:
            result[title].append(line)
    return result


def options(title, lines):
    """The options of one section: '<section>: [-s ]--long <switch|value|optional value>'."""
    found = []
    for line in lines:
        match = OPTION.match(line)
        if match:
            short, long_name = match.group(1), match.group(2) or match.group(3)
            kind = {None: "switch", "arg": "value"}.get(match.group(4), "optional value")
            name = f"-{short} --{long_name}" if short else f"--{long_name}"
            found.append(f"{title}: {name} {kind}")
    return found


def algorithms(lines):
    """The registered algorithms from the -a paragraph: '<mnemonic>: <name>'."""
    found, inside = [], False
    for line in lines:
        if "algorithms have been registered:" in line:
            inside = True
        elif inside and not line.strip():
            break
        elif inside:
            match = re.match(r"^\s+([\w-]+):  (.*)$", line)
            if match:
                found.append(f"{match.group(1)}: {match.group(2).strip()}")
            elif found:
                found[-1] += " " + line.strip()
    if not found:
        sys.exit("api-surface: no registered algorithm in the help of -a (has its text changed?)")
    return found


def consumer_lists(program, work):
    """Parts 1 and 2. Returns (algorithms, options, the consumers this build has)."""
    general = sections(run([program, "--show_all"], work))
    match = re.search(r"available consumers: ([^)]*)\)", run([program, "--help"], work))
    if not match:
        sys.exit("api-surface: geneva-optimize --help names no available consumers")
    built = [c.strip() for c in match.group(1).split(",")]
    opts = []
    for title, lines in general.items():
        if title != "Further consumer options":  # that of the default consumer, listed below
            opts += options(title, lines)
    for consumer in built:
        own = sections(run([program, "-c", consumer, "--show_all"], work))
        opts += consumer_options(consumer, general, own)
    return algorithms(general["Optimization options"]), opts, built


def consumer_options(consumer, general, own):
    """The options a consumer adds to the help, from the sections of the default consumer's run
    (@p general) and of the consumer's own run (@p own): its visible options -- those of the
    section "Consumer options" that the default run does not show -- and its further ones, all
    under "Consumer options [<consumer>]"."""
    title = f"Consumer options [{consumer}]"
    shown = set(options(title, general.get("Consumer options", [])))
    visible = [o for o in options(title, own.get("Consumer options", [])) if o not in shown]
    return visible + options(title, own.get("Further consumer options", []))


def consumers_in_tree(root):
    """The consumers the tree has, built here or not: those whose module source Geneva's build names
    (SET ( _GENEVA_CONSUMER_SOURCE_<consumer> ... ) in libs/geneva/src/CMakeLists.txt)."""
    text = (root / "libs" / "geneva" / "src" / "CMakeLists.txt").read_text()
    return set(re.findall(r"SET \( _GENEVA_CONSUMER_SOURCE_([\w-]+) ", text))


def keep_unbuilt(generated, tracked, built, existing):
    """The tracked lines of a consumer this build does not have -- its options and its library -- are
    kept as they are (they are not compared), if the tree still has the consumer (@p existing); those
    of a consumer the tree no longer has are dropped."""
    def unbuilt(line):
        match = (re.match(r"Consumer options \[([\w-]+)\]:", line)
                 or re.match(r"\w+Targets\.cmake: \w+::courtier-([\w-]+) ", line))
        return match is not None and match.group(1) not in built and match.group(1) in existing
    return generated + [line for line in tracked if unbuilt(line)]


# -- Part 3: the keys of the configuration files --------------------------------------------------

def json_type(value):
    """The JSON type of a default value (an integer and a number apart)."""
    if isinstance(value, bool):
        return "bool"
    if isinstance(value, list):
        inner = sorted({json_type(v) for v in value})
        return f"array of {'/'.join(inner)}" if inner else "array"
    return {type(None): "null", int: "integer", float: "number", str: "string",
            dict: "object"}[type(value)]


def keys(node, path, found):
    """Collects '<path> <type>' of every parameter entry (an object with a "value") below @p node."""
    for key, value in node.items():
        if not isinstance(value, dict) or (not path and key == "header"):
            continue
        if "value" in value:
            names = value.get("names")
            kind = "enum " + "|".join(names) if names else json_type(value.get("default"))
            found.append(f"{path}{key} {kind}")
        else:
            keys(value, f"{path}{key}.", found)


def config_keys(generator, work):
    """Part 3: the standard configuration files, written timestamp-free into the work directory."""
    (work / "config").mkdir(parents=True, exist_ok=True)
    run([generator, "--update_configs"], work, dict(os.environ, GEM_CONFIG_REFERENCE="1"))
    found = []
    for path in sorted((work / "config").glob("*.json")):
        entries = []
        keys(json.loads(path.read_text()), "", entries)
        found += [f"{path.name}: {entry}" for entry in entries]
    return found


# -- Part 4: the public members of the classes a user's program names -----------------------------

# The classes and namespaces of the list, each with the members it lists: None lists every public and
# protected member, a tuple only those of these names (a class that also carries what the algorithms
# and courtier use, an algorithm of which a program names only its identity, a namespace of which only
# these functions, enumerations and constants are a user's).
GENEVA, GENOME, OA = "Gem::Geneva", "Gem::Geneva::Genome", "Gem::Geneva::OptimizationAlgorithms"
ALGORITHM = ("class_name", "oa_mnemonic", "oa_algorithm_name", "settings_type")
ALGORITHMS = ["GEvolutionaryAlgorithm", "GSwarmAlgorithm", "GStandardPSO2011",
              "GAntColonyOptimization", "GConjugateGradientDescent", "GNelderMead", "GParameterScan",
              "GSepCmaEvolutionStrategy", "GCmaEvolutionStrategy",
              "GGeneralizedSimulatedAnnealing"]
MONITORS = ["GRecordingMonitor", "GPlottingMonitor", "GStandardMonitor", "GFitnessMonitor",
            "GCollectiveMonitor", "GProgressPlotMonitor", "GAllSolutionsMonitor", "GNAdaptionsMonitor",
            "GAdaptorPropertyMonitor", "GProcessingTimesMonitor", "GMetaOptimizationMonitor"]
# The halt criteria an algorithm registers itself, of which a program makes an object for a combination
OWN_CRITERIA = ["GSearchDistributionAlgorithm::GTolX", "GSearchDistributionAlgorithm::GEqualFunValues",
                "GSearchDistributionAlgorithm::GStagnation", "GCmaEvolutionStrategy::GNoEffectCoord",
                "GCmaEvolutionStrategy::GNoEffectAxis", "GCmaEvolutionStrategy::GConditionCov",
                "GConjugateGradientDescent::GNoDescent", "GParameterScan::GScanComplete",
                "GErrorEstimation::GErrorsEstimated", "GMetaEvolutionaryAlgorithm::GDurationLookAhead"]
ENTRIES = {
    f"{GENEVA}::GOptimizer": None, f"{GENEVA}::Interface::GOptimizerIT": None,
    f"{GENEVA}::OptimizationSteps": None, f"{GENEVA}::GOptimizationCall": None,
    f"{GENEVA}::GOptimizationDescription": None,
    GENEVA: ("runOptimization", "individualManifest", "MaxMode", "ActivityMode", "AdaptionMode",
             "EvaluationPolicy", "InfoMode", "ConstraintCombinerPolicy"),
    f"{GENEVA}::Fitness": None,
    f"{GENOME}::GGenomeBuilder": None, f"{GENOME}::GParameterAdderT": None,
    f"{GENOME}::GContainerHandle": None, f"{GENOME}::ContainerPath": None,
    f"{GENOME}::GParameterHandleT": None, f"{GENOME}::Bounds": None,
    f"{GENOME}::Unbounded": None, f"{GENOME}::GGenomeData": None, f"{GENOME}::GGenomeT": None,
    f"{GENOME}::GGenomeSettings": None, f"{GENOME}::GIndividualFactoryT": None,
    f"{GENOME}::GGenome": ("setGenome", "parameterValues", "fpParameterValues",
                           "countParameters", "setParameterValues", "bounds", "randomInit",
                           "fitness", "rawFitness", "transformedFitness", "settings",
                           "checkSettings", "setNumberOfResults", "numberOfResults",
                           "addConstraint", "clearConstraints", "evaluate"),
    "Gem::Common": ("setting", "settingGroup", "makeMember", "AUTOMATIC",
                    "GEM_MODULE_MANIFEST_SYMBOL", "CONFIG_REFERENCE_ENV", "CONFIG_BASE_DIR_ENV"),
    "Gem::Common::GSettingT": None, "Gem::Common::GReflectiveInterfaceAccess": None,
    OA: ("makeAdaptionConfig", "defaultAdaptionConfig", "AUTOMATIC", "StepControl", "SortingMode",
         "ParentChoice", "UpdateRule", "HaltAction", "HaltKind", "HaltScope", "allOf",
         "anyOf", "notReached"),
    f"{OA}::Halt": None, f"{OA}::HaltContext": None, f"{OA}::RunStatus": None,
    f"{OA}::GHaltCriterion": None, f"{OA}::GHaltCriterionT": None, f"{OA}::GStallCriterion": None,
    f"{OA}::GActionCriterionT": None, f"{OA}::GIterationCriterion": None,
    f"{OA}::GEvaluationCriterion": None, f"{OA}::GDurationCriterion": None,
    f"{OA}::GAnyOfCriterion": None, f"{OA}::GNotReachedCriterion": None,
    f"{OA}::GQualityCriterion": None, f"{OA}::GAllOfCriterion": None,
    f"{OA}::GOptimizationAlgorithmBase": None, f"{OA}::GOptimizationAlgorithmSettings": None,
    f"{OA}::GParentChildSettings": None, f"{OA}::GAdaptionConfig": None,
    f"{OA}::GaussSettings": None, f"{OA}::BiGaussSettings": None, f"{OA}::FlipSettings": None,
    f"{OA}::GAdaptionRules": None, f"{OA}::GGroupConfigHandleT": None, f"{OA}::GGroupSelectionHandle": None,
    f"{OA}::GStandaloneAdaptor": None,
    # The monitors a program registers or derives from, the constraints a problem adds, the launcher
    f"{OA}::GMonitorBase": None,
    **{f"{GENEVA}::{m}": None for m in MONITORS},
    f"{GENOME}::GConstraint": None, f"{GENOME}::GConstraintCombiner": None,
    "Gem::Courtier::GLauncherT": None,
    # The hooks of weft's codec bases that a codec of a user may offer (the rest of a codec's hooks
    # are listed in the class comments of the two bases)
    "Gem::Weft::GOArchiveT": ("put_array",), "Gem::Weft::GIArchiveT": ("get_array",),
    **{f"{OA}::{a}": ALGORITHM for a in ALGORITHMS},
    **{f"{OA}::{c}": (c.split("::")[1],) for c in OWN_CRITERIA},
    **{f"{OA}::{a}Settings": None for a in ALGORITHMS},
}

# The role of the user who calls a class's members, for who-calls-what.md: the class (or, for a namespace,
# each member by name) is a problem author's (derives from GGenomeT, defines the genome), a program
# author's (configures and starts a run), a monitor author's (observes a run, overrides its hook) or an
# algorithm author's (derives from the base of the algorithms). What no entry names is "unassigned". On
# this-> inside a problem class, the members of GGenomeT itself and the names ENTRIES lists for GGenome
# are the problem author's; every other member that class inherits is called by the algorithms and by
# courtier on an individual, and is the algorithm author's.
PROBLEM, PROGRAM, MONITOR, ALGORITHMIST = ("problem author", "program author", "monitor author",
                                           "algorithm author")
ROLES = {
    **{f"{GENOME}::{c}": PROBLEM for c in ("GGenomeBuilder", "GParameterAdderT", "GContainerHandle",
                                           "ContainerPath", "GParameterHandleT", "Bounds", "Unbounded",
                                           "GGenomeData", "GGenomeT", "GGenomeSettings",
                                           "GIndividualFactoryT", "GGenome", "GConstraint",
                                           "GConstraintCombiner")},
    "Gem::Common::GSettingT": PROBLEM, "Gem::Common::GReflectiveInterfaceAccess": PROBLEM,
    **{f"{GENEVA}::{c}": PROGRAM for c in ("GOptimizer", "Interface::GOptimizerIT", "OptimizationSteps",
                                           "GOptimizationCall", "GOptimizationDescription", "Fitness")},
    "Gem::Courtier::GLauncherT": PROGRAM,
    **{f"{OA}::{c}": PROGRAM for c in ("GOptimizationAlgorithmSettings", "GParentChildSettings",
                                       "GAdaptionConfig", "GaussSettings", "BiGaussSettings",
                                       "FlipSettings", "GAdaptionRules", "GGroupConfigHandleT",
                                       "GGroupSelectionHandle", "GStandaloneAdaptor", "Halt", "HaltContext",
                                       "RunStatus", "GHaltCriterion", "GHaltCriterionT", "GStallCriterion",
                                       "GActionCriterionT", "GEvaluationCriterion", "GDurationCriterion",
                                       "GAnyOfCriterion", "GNotReachedCriterion",
                                       "GIterationCriterion", "GQualityCriterion", "GAllOfCriterion",
                                       *OWN_CRITERIA, *ALGORITHMS,
                                       *(f"{a}Settings" for a in ALGORITHMS))},
    f"{OA}::GOptimizationAlgorithmBase": ALGORITHMIST,
    **{f"{OA}::GMonitorBase": MONITOR, **{f"{GENEVA}::{m}": MONITOR for m in MONITORS}},
    GENEVA: {"runOptimization": PROGRAM, "individualManifest": PROBLEM, "ActivityMode": PROBLEM,
             "MaxMode": PROBLEM, "EvaluationPolicy": PROBLEM, "ConstraintCombinerPolicy": PROBLEM,
             "AdaptionMode": PROGRAM, "InfoMode": MONITOR},
    "Gem::Common": {"setting": PROBLEM, "settingGroup": PROBLEM, "makeMember": PROBLEM,
                    "GEM_MODULE_MANIFEST_SYMBOL": PROGRAM, "CONFIG_REFERENCE_ENV": PROGRAM,
                    "CONFIG_BASE_DIR_ENV": PROGRAM},
    OA: {"makeAdaptionConfig": PROGRAM, "defaultAdaptionConfig": PROGRAM, "StepControl": PROGRAM,
         "SortingMode": PROGRAM, "ParentChoice": PROGRAM, "UpdateRule": PROGRAM,
         "AUTOMATIC": PROGRAM, "HaltAction": PROGRAM, "HaltKind": PROGRAM, "HaltScope": PROGRAM,
         "allOf": PROGRAM, "anyOf": PROGRAM, "notReached": PROGRAM},
}
THIS_ROOT = f"{GENOME}::GGenomeT"


def text(element):
    """The text of a Doxygen XML element with its references, its blanks normalized."""
    if element is None:
        return ""
    words = " ".join("".join(element.itertext()).split())
    return re.sub(r"([<(])\s+", r"\1", re.sub(r"\s+([>,&*)])", r"\1", words))


def base_entry(compound_name, base):
    """The line of a base class of a listed class. A base whose qualified name the source splits
    after "::" is refused: Doxygen does not resolve it, and the inherited members would be missing."""
    name = text(base)
    if ":: " in name:
        sys.exit(f"api-surface: the base {name} of {compound_name} is split after '::' in the source; "
                 "write its qualified name in one piece (Doxygen does not resolve it otherwise)")
    if re.search(r"(?<![\w:])OA::", name):
        sys.exit(f"api-surface: the base {name} of {compound_name} names the alias OA::, which Doxygen "
                 "does not resolve inside Gem::Geneva; write Gem::Geneva::OptimizationAlgorithms::")
    return f"{compound_name}: base {base.get('prot')} {name}"


def signature(member):
    """A member as a user's code meets it: kind, type, name and parameter types (with their
    defaults), qualifiers; the names of the parameters are left out (no user code names them)."""
    words = [member.get("prot")]
    if member.get("static") == "yes":
        words.append("static")
    if member.get("virt") in ("virtual", "pure-virtual"):
        words.append(member.get("virt"))
    params = member.find("templateparamlist")
    if params is not None:
        words.append("template<" + ", ".join(text(p.find("type")) for p in params) + ">")
    kind = member.get("kind")
    words += [kind] if kind != "function" else []
    words += [text(member.find("type")), member.findtext("name")]
    line = " ".join(w for w in words if w)
    if kind == "function":
        args = member.findtext("argsstring") or ""
        depth, end = 0, len(args)
        for i, char in enumerate(args):  # the qualifiers follow the parenthesis of the parameters
            depth += {"(": 1, ")": -1}.get(char, 0)
            if char == ")" and depth == 0:
                end = i + 1
                break
        types = [text(p.find("type")) + (f" = {text(p.find('defval'))}"
                                         if p.find("defval") is not None else "")
                 for p in member.findall("param")]
        line += "(" + ", ".join(t for t in types if t) + ")" + " ".join([""] + args[end:].split())
    elif kind == "enum":
        line += " {" + ", ".join(v.findtext("name") for v in member.findall("enumvalue")) + "}"
    elif kind == "variable" and member.find("initializer") is not None:
        # One line, also where the formatter wrapped the initializer over several (text() joins them)
        line += " " + text(member.find("initializer"))
    return line


def entry(member):
    """The line of a member of a listed class, or None: a public or protected member as signature()
    gives it; a private virtual function the class declares (it overrides none) as a hook, since a
    user's class overrides it (the hook of a monitor, observe_())."""
    if member.get("kind") == "friend":
        return None
    if member.get("prot") in ("public", "protected"):
        return signature(member)
    if (member.get("prot") == "private" and member.get("virt") in ("virtual", "pure-virtual")
            and member.find("reimplements") is None):
        return "hook " + signature(member)
    return None


def doxygen_xml(doxygen, doxyfile, inputs, work):
    """Runs Doxygen over the headers with the configuration of doc-<library>; returns the directory of
    its XML and the compounds {qualified name: refid} of the classes, structs and namespaces."""
    out = work / "doxygen"
    config = work / "Doxyfile"
    config.write_text(pathlib.Path(doxyfile).read_text() + "\n" + "\n".join([
        "INPUT = " + " ".join(inputs), f"OUTPUT_DIRECTORY = {out}", "GENERATE_HTML = NO",
        "GENERATE_XML = YES", "HAVE_DOT = NO", "SOURCE_BROWSER = NO", "REFERENCED_BY_RELATION = NO",
        "REFERENCES_RELATION = NO", "TAGFILES =", "GENERATE_TAGFILE =", "USE_MATHJAX = YES",
        f"WARN_LOGFILE = {work / 'doxygen-warnings.log'}"]) + "\n")
    run([doxygen, str(config)], pathlib.Path(doxyfile).parent)
    index = ElementTree.parse(out / "xml" / "index.xml").getroot()
    return out / "xml", {c.findtext("name"): c.get("refid") for c in index.iter("compound")
                         if c.get("kind") in ("class", "struct", "namespace")}


def members(xml, refids):
    """Part 4: the members of the classes ENTRIES names, as (class, member name, line) -- the line
    of base classes has no name."""
    names = {refid: name for name, refid in refids.items()}
    found = []
    for compound_name, wanted in ENTRIES.items():
        if compound_name not in refids:
            sys.exit(f"api-surface: Doxygen documents no {compound_name} (renamed or removed? Then "
                     "ENTRIES in CMakeModules/ApiSurface.py follows, and the lists are accepted)")
        compound = ElementTree.parse(xml / f"{refids[compound_name]}.xml").getroot().find(
            "compounddef")
        listed = set()

        def add(name, entry):
            if wanted is None or name in wanted:
                found.append((compound_name, name, f"{compound_name}: {entry}"))
                listed.add(name)
        for base in compound.findall("basecompoundref"):
            found.append((compound_name, None, base_entry(compound_name, base)))
        for member in compound.iter("memberdef"):
            if (line := entry(member)) is not None:
                add(member.findtext("name"), line)
        for member in compound.iter("member"):  # inherited: by name (its base's list has more)
            base = member.get("refid").rsplit("_1", 1)[0]
            if member.get("prot") in ("public", "protected") and base != refids[compound_name]:
                add(member.findtext("name"),
                    f"{member.get('prot')} {member.findtext('name')} (from {names.get(base, base)})")
        if wanted is not None and set(wanted) - listed:
            sys.exit(f"api-surface: {compound_name} has no public member "
                     f"{', '.join(sorted(set(wanted) - listed))} (renamed or removed? Then ENTRIES in "
                     "CMakeModules/ApiSurface.py follows, and the lists are accepted)")
    return found


# -- Part 7: what a class derived from GGenomeT sees on this-> ------------------------------------

def template_arguments(name):
    """The arguments of a template-id as written: 'A<b, C<d>>' gives ['b', 'C<d>']."""
    start, end = name.find("<"), name.rfind(">")
    if start < 0 or end < start:
        return []
    depth, arguments, current = 0, [], ""
    for char in name[start + 1:end]:
        depth += {"<": 1, ">": -1}.get(char, 0)
        if char == "," and depth == 0:
            arguments.append(current.strip())
            current = ""
        else:
            current += char
    return arguments + [current.strip()]


def qualified(name, scope, refids):
    """The documented class that @p name (as written in the class @p scope) means, searching the
    enclosing namespaces outwards; None if Doxygen documents none."""
    parts = scope.split("::")[:-1]
    bare = name.split("<")[0].strip()
    for depth in range(len(parts), -1, -1):
        candidate = "::".join(parts[:depth] + [bare])
        if candidate in refids:
            return candidate
    return None


def this_members(root, xml, refids):
    """Part 7: (declaring class, member name, line) of every public and protected member of @p root
    and of each class it derives from, through the template arguments a base is given (a base that
    is a template parameter, parent_type, is the argument written for it). A class derived from root
    sees these on this->; private members, friends and hooks are not visible there."""
    found, seen = [], set()

    def visit(name, arguments):
        compound = ElementTree.parse(xml / f"{refids[name]}.xml").getroot().find("compounddef")
        parameters = [text(p).split()[-1] for p in compound.findall("templateparamlist/param")]
        key = (name, tuple(arguments.get(p) for p in parameters))
        if key in seen:
            return
        seen.add(key)
        for member in compound.iter("memberdef"):
            if member.get("prot") in ("public", "protected") and member.get("kind") != "friend":
                found.append((name, member.findtext("name"), f"{name}: {signature(member)}"))
        for base in compound.findall("basecompoundref"):
            if base.get("prot") == "private":
                continue
            written = text(base)
            if written in arguments:  # the base is a template parameter
                target, given = qualified(arguments[written], name, refids), {}
            else:
                target = qualified(written, name, refids)
                given = {}
                if target is not None:
                    subparams = [text(p).split()[-1] for p in ElementTree.parse(
                        xml / f"{refids[target]}.xml").getroot().find("compounddef").findall(
                            "templateparamlist/param")]
                    given = dict(zip(subparams, (arguments.get(a) or qualified(a, name, refids) or a
                                                 for a in template_arguments(written))))
            if target is not None:
                visit(target, given)
    visit(root, {})
    return found


# -- Part 8: who calls what -----------------------------------------------------------------------

def role_of(cls, name):
    """The role of ROLES for member @p name of class @p cls (a base line has no name), or None."""
    role = ROLES.get(cls)
    return role.get(name) if isinstance(role, dict) else role


def who_calls_what(listed, this):
    """Part 8: the page who-calls-what.md from the members (cls, name, line) of members.txt and the
    members of this-> (this_members()): one section per role, a class's members under its name."""
    called = set(ENTRIES[f"{GENOME}::GGenome"])
    groups = {role: {} for role in (PROBLEM, PROGRAM, MONITOR, ALGORITHMIST, None)}
    for cls, name, line in listed:
        groups[role_of(cls, name)].setdefault(cls, []).append(line.split(": ", 1)[1])
    for cls, name, line in this:
        role = PROBLEM if cls == THIS_ROOT or name in called else ALGORITHMIST
        if role == ALGORITHMIST:
            groups[role].setdefault(f"this-> of a problem class, from {cls}", []).append(
                line.split(": ", 1)[1])
    unassigned = sum(len(lines) for lines in groups[None].values())
    page = ["# Who calls what", "",
            "Generated by `make api-surface` from `members.txt` and `genome-this.txt`; not edited by "
            "hand. A class of `members.txt` -- or, for a namespace, a member of it -- belongs to the "
            "role that `ROLES` in `CMakeModules/ApiSurface.py` assigns it: the **problem author** "
            "derives from `GGenomeT` and defines the genome, the **program author** configures and "
            "starts a run, the **monitor author** observes a run and overrides its hook, the "
            "**algorithm author** derives from the base of the algorithms. On `this->` inside a "
            "problem class, the members of `GGenomeT` and the calls that `ENTRIES` lists for "
            "`GGenome` are the problem author's; everything else that class inherits is called by "
            "the algorithms and by courtier on an individual, and is the algorithm author's. A "
            "member that no role names is listed under *Unassigned*.", ""]
    for role in groups:
        classes = groups[role]
        page += [f"## {role.capitalize() if role else 'Unassigned'} "
                 f"({sum(len(v) for v in classes.values())} members)", ""]
        for cls in sorted(classes):
            page += [f"### {cls}", ""] + [f"- `{line}`" for line in sorted(classes[cls])] + [""]
    return page[:-1], unassigned


# -- Part 5: the code blocks of the guide, compiled -----------------------------------------------

MARKER = re.compile(r"^\s*<!-- compiled: (\S+) \[([\w-]+)\] -->$")
FENCE = re.compile(r"^(\s*)```(cpp|cmake)$")
REGION = re.compile(r"^\s*(?://|#)! \[([\w-]+)\]$")


def region(path, anchor):
    """The lines between the two markers @p anchor of a file, dedented; markers of other regions
    inside it are left out. None if the file does not have the region."""
    lines = path.read_text().splitlines() if path.is_file() else []
    marks = [i for i, line in enumerate(lines)
             if (match := REGION.match(line)) and match.group(1) == anchor]
    if len(marks) != 2:
        return None
    inner = [line for line in lines[marks[0] + 1:marks[1]] if not REGION.match(line)]
    return textwrap.dedent("\n".join(inner)).splitlines()


def guide_blocks(guide, source):
    """Part 5: every C++ and CMake block of the guide -- and every @code block of a header's comments,
    its leading asterisks removed -- is the region of a program of the tree that is built and run,
    named by the comment line before the block. Returns the differences."""
    lines = guide.read_text().splitlines()
    header = guide.suffix == ".hpp"
    if header:
        lines = [re.sub(r"^\s*\* ?", "", line) for line in lines]
    open_fence, close = (re.compile(r"^()@code$"), "@endcode") if header else (FENCE, "```")
    differences = []
    for i, line in enumerate(lines):
        fence = open_fence.match(line)
        if not fence:
            continue
        end = next(j for j in range(i + 1, len(lines)) if lines[j].strip() == close)
        block = textwrap.dedent("\n".join(lines[i + 1:end])).splitlines()
        where = f"{guide.name}:{i + 1}"
        marker = MARKER.match(lines[i - 1]) if i > 0 else None
        if not marker:
            differences.append(f"{where}: a code block without the line "
                               "'<!-- compiled: <file> [<anchor>] -->' before it (compiled nowhere)")
            continue
        compiled = region(source / marker.group(1), marker.group(2))
        if compiled is None:
            differences.append(f"{where}: {marker.group(1)} has no region [{marker.group(2)}]")
        elif compiled != block:
            differences += difflib.unified_diff(block, compiled, where,
                                                f"{marker.group(1)} [{marker.group(2)}]",
                                                lineterm="", n=1)
    return differences


# -- Part 6: the build interface ------------------------------------------------------------------

def build_interface(modules, package, exported, program, build_config=None, pkgconfig=None):
    """Part 6: each function the installed CMake modules define, with the number of its leading
    arguments ("more" if it takes further ones) and the keywords it parses; the package, with the
    variables its configuration file sets; the targets it exports; the pkg-config files; the program
    geneva-optimize; each setting (a line KEY=value) of the build driver's configuration file. That a project uses them
    against an installation is held by the test GenevaInstalledPackageProbes (the project template
    built against an installation)."""
    found = []
    for module in modules:
        source = pathlib.Path(module).read_text()
        for match in re.finditer(r"^\s*(?:FUNCTION|MACRO)\s*\(\s*(\w+)([^)]*)\)(.*?)^\s*END(?:FUNCTION|MACRO)",
                                 source, re.IGNORECASE | re.MULTILINE | re.DOTALL):
            if match.group(1).startswith("_"):
                continue  # an internal helper of the module
            words = set()
            for call in re.finditer(r"CMAKE_PARSE_ARGUMENTS\s*\(([^)]*)\)", match.group(3), re.I):
                for quoted in re.findall(r'"([^"]*)"', call.group(1)):
                    words.update(word for word in quoted.split(";") if word)
            more = ", more" if re.search(r"\$\{ARG[NV]\}", match.group(3)) and not words else ""
            found.append(f"{pathlib.Path(module).name}: {match.group(1)}"
                         f"({len(match.group(2).split())} arguments{more}) {' '.join(sorted(words))}".rstrip())
    if package:
        name = package.name.removesuffix("Config.cmake")
        found.append(f"{package.name}: package {name}")
        found += [f"{package.name}: variable {variable}" for variable in
                  re.findall(rf"^\s*set\(({name.upper()}_\w+)", package.read_text(), re.M | re.I)]
    for targets in sorted(exported.glob("*/*Targets.cmake")) if exported else []:
        found += [f"{targets.name}: {target} {kind.lower() or 'executable'}" for target, kind in
                  re.findall(r"^add_(?:library|executable)\((\S+) (\w*) ?IMPORTED\)", targets.read_text(), re.M)]
    found += [f"pkg-config {file.stem}" for file in sorted(pkgconfig.glob("*.pc"))] if pkgconfig else []
    if program:
        found.append(f"program {pathlib.Path(program).name}")
    if build_config:
        found += [f"{build_config.name}: setting {key}" for key in
                  re.findall(r"^\s*([A-Za-z_]\w*)=", build_config.read_text(), re.M)]
    return found


# -- Generate or compare ---------------------------------------------------------------------------

def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--mode", choices=["generate", "check"], required=True)
    parser.add_argument("--dest", required=True, type=pathlib.Path, help="docs/api-surface")
    parser.add_argument("--work", required=True, type=pathlib.Path, help="a directory to write to")
    parser.add_argument("--accept", required=True, help="the command that regenerates the lists")
    parser.add_argument("--optimizer", help="the program geneva-optimize (parts 1 and 2)")
    parser.add_argument("--config-generator",
                        help="a program whose --update_configs writes the standard configuration")
    parser.add_argument("--cmake-modules", help="the installed CMake modules, separated by commas")
    parser.add_argument("--package-config", type=pathlib.Path,
                        help="the package's configuration file in the build tree (part 6)")
    parser.add_argument("--exported-targets", type=pathlib.Path,
                        help="the directory where CMake writes the export file it installs "
                             "(<build>/CMakeFiles/Export; part 6)")
    parser.add_argument("--pkg-config", type=pathlib.Path,
                        help="the directory of the generated pkg-config files (part 6)")
    parser.add_argument("--build-config", type=pathlib.Path,
                        help="the build driver's configuration file, scripts/genevaConfig.gcfg (part 6)")
    parser.add_argument("--guide", type=pathlib.Path, nargs="+",
                        help="the guide and the headers whose code blocks are regions of programs "
                             "(part 5, check only)")
    parser.add_argument("--doxygen", help="the doxygen program (part 4)")
    parser.add_argument("--doxyfile", help="the Doxyfile of doc-geneva in the build tree")
    parser.add_argument("--doxygen-input", nargs="+", help="the header directories")
    args = parser.parse_args()
    args.work.mkdir(parents=True, exist_ok=True)

    lists, built = {}, []
    if args.optimizer:
        algos, opts, built = consumer_lists(args.optimizer, args.work)
        lists.update({"algorithms.txt": algos, "options.txt": opts})
    if args.config_generator:
        lists["keys.txt"] = config_keys(args.config_generator, args.work / "keys")
    if args.cmake_modules:
        lists["build-interface.txt"] = build_interface(args.cmake_modules.split(","),
                                                       args.package_config, args.exported_targets,
                                                       args.optimizer, args.build_config, args.pkg_config)
    if args.doxygen:
        xml, refids = doxygen_xml(args.doxygen, args.doxyfile, args.doxygen_input, args.work)
        listed, this = members(xml, refids), this_members(THIS_ROOT, xml, refids)
        page, unassigned = who_calls_what(listed, this)
        if args.mode == "generate":
            print(f"api-surface: {unassigned} members in no role of who-calls-what.md")
        lists.update({"members.txt": [line for _, _, line in listed],
                      "genome-this.txt": [line for _, _, line in this], PAGE: page})
    if not lists and not args.guide:
        sys.exit("api-surface: no part selected")

    differences = []
    for name, generated in lists.items():
        tracked_file = args.dest / name
        tracked = tracked_file.read_text().splitlines() if tracked_file.exists() else []
        if name in ("options.txt", "build-interface.txt"):
            generated = keep_unbuilt(generated, tracked, built,
                                     consumers_in_tree(args.dest.parent.parent))
        if name != PAGE:  # the page keeps its order and its blank lines
            generated = sorted(set(generated))
        if args.mode == "generate":
            tracked_file.parent.mkdir(parents=True, exist_ok=True)
            tracked_file.write_text("".join(line + "\n" for line in generated))
            print(f"api-surface: wrote {tracked_file} ({len(generated)} entries)")
        elif generated != tracked:
            differences += difflib.unified_diff(tracked, generated, f"tracked {name}",
                                                f"from this build {name}", lineterm="", n=0)
    guide = [difference for path in args.guide or [] if args.mode == "check"
             for difference in guide_blocks(path, args.dest.parent.parent)]
    if guide:
        print("\n".join(guide))
    if differences:
        print("\n".join(differences))
        sys.exit("api-surface: the public surface differs from docs/api-surface/ (above: - tracked,"
                 " + this build).\nIf the change is intended, accept it with\n  " + args.accept +
                 "\nand commit the changed lists with it.")
    if guide:
        sys.exit("api-surface: the code blocks of the guide and the class comments differ from the "
                 "programs that compile them (above: - the text, + the program).\nEdit the text and the program "
                 "together, so that they agree.")
    if args.mode == "check":
        lists.update({path.name: [] for path in args.guide or []})
        print(f"api-surface: unchanged ({', '.join(lists)}"
              + (f"; consumers built: {', '.join(built)})" if built else ")"))


if __name__ == "__main__":
    main()
