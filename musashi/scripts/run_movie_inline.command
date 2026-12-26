#!/bin/bash
# Same test without rebuilding, with the RPC end functions run inline (old behaviour).
export PS2X_RPC_CALLBACK=inline
bash "$HOME/Musashi Port/console/movie_test.sh" skip
echo
echo "Finished. You can close this window."
