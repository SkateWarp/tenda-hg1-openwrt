#!/usr/bin/env python3
"""Generate stock-U-Boot instructions from the checked image components."""

from check_package import inspect, write_stock_instructions

if __name__ == '__main__':
    write_stock_instructions(inspect())
