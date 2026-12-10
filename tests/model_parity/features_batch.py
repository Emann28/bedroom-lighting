# Vectorised copy of extract_features() from tools/Sleep_Detection.py, for checking the C port.
import numpy as np
def features_batch(X):              # X: (n, 768) already in the rotated 32x24 order
    G = X.reshape(-1, 32, 24).astype(np.float64)
    amb = np.percentile(G.reshape(len(G), -1), 20, axis=1)[:, None, None]
    norm = np.maximum(0, G - amb)
    mask = (norm > 2.5)
    tm = norm.sum((1, 2)) + 1e-6
    rows, cols = np.indices((32, 24))
    yc = (rows * norm).sum((1, 2)) / tm
    xc = (cols * norm).sum((1, 2)) / tm
    ys = np.sqrt((((rows - yc[:, None, None]) ** 2) * norm).sum((1, 2)) / tm)
    xs = np.sqrt((((cols - xc[:, None, None]) ** 2) * norm).sum((1, 2)) / tm)
    ar = ys / (xs + 1e-6)
    top = norm[:, :15, :].sum((1, 2)); bot = norm[:, 15:, :].sum((1, 2)) + 1e-6
    return np.column_stack([yc, xc, ys, xs, ar, top / bot, norm[:, :15, :].max((1, 2)),
                            mask.sum((1, 2)), norm.max((1, 2))])
