Rewrite `choose_rate` as two small matches, first on the worker's own
setting and then on the default, instead of a match that returns from inside
one of its arms. The rate it chooses must not change for any pair of
settings.
