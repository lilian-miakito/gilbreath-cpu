# Gilbreath verification to 10¹⁶

This CPU run verified Gilbreath's conjecture for the 279,238,341,033,925 primes below 10¹⁶ and found stabilization order 969.

[Paper](finite-verification.pdf) · [Final certificate](evidence/final.json) · [Deepest witness](evidence/deepest-witness.csv)

Check the archived calculation with Python 3.

```sh
python3 campagne.py verify evidence
```

The C9g run used [executer.sh](executer.sh) and the [C9g profile](gilbreath-cpu/config/c9g-48xlarge.hpp).
