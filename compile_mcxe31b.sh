#!/bin/bash
rm -rf build/
west build -b frdm_mcxe31b --shield lcd_par_s035_8080
