"""Recompute normalized Schema v1 outputs from run.json and untouched native evidence."""
import argparse
from BenchmarkData import Analyze, kExitCodes


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    arguments = parser.parse_args()
    validation = Analyze(arguments.directory)
    print(validation)
    raise SystemExit(kExitCodes[validation["status"]])
