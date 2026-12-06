#!/bin/bash
rm -rf build/
west build -b frdm_mcxn947/mcxn947/cpu0 --shield lcd_par_s035_8080
