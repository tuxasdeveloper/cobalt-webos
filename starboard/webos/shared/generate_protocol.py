# SPDX-License-Identifier: Apache-2.0

import subprocess
import sys


def main():
    scanner, xml, header, code = sys.argv[1:]
    subprocess.run([scanner, "client-header", xml, header], check=True)
    subprocess.run([scanner, "private-code", xml, code], check=True)


if __name__ == "__main__":
    main()
