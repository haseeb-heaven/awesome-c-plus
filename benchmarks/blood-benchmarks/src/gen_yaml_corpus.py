#!/usr/bin/env python3
"""Generate the deterministic YAML corpora (k8s.yaml, gha.yaml, flow.yaml).
Adapted from anomalyco/blood-benchmarks benches/yaml/run.sh (MIT)."""
import os, sys
out = sys.argv[1]
k8s = []
for i in range(1800):
    k8s.append(f"""---
apiVersion: apps/v1
kind: Deployment
metadata:
  name: service-worker-{i:04d}
  namespace: production-cluster-{i % 8}
  labels:
    app.kubernetes.io/name: worker
    app.kubernetes.io/instance: worker-{i:04d}
    tier: backend
    release: v2.{i % 10}.{i % 50}
  annotations:
    prometheus.io/scrape: "true"
    prometheus.io/port: "9090"
spec:
  replicas: {(i % 5) + 1}
  revisionHistoryLimit: 5
  selector:
    matchLabels:
      app: worker-{i:04d}
  template:
    metadata:
      labels:
        app: worker-{i:04d}
        version: stable
    spec:
      serviceAccountName: worker-sa
      containers:
        - name: main
          image: ghcr.io/example/worker:2.{i % 10}.{i % 50}
          imagePullPolicy: IfNotPresent
          ports:
            - name: http
              containerPort: 8080
              protocol: TCP
            - name: metrics
              containerPort: 9090
              protocol: TCP
          env:
            - name: LOG_LEVEL
              value: info
            - name: WORKER_ID
              value: "w-{i:04d}"
            - name: MAX_CONCURRENCY
              value: "{16 + (i % 48)}"
            - name: FEATURE_FAST_PATH
              value: "enabled"
          resources:
            requests:
              cpu: 250m
              memory: 256Mi
            limits:
              cpu: 1000m
              memory: 1Gi
""")
open(os.path.join(out, "k8s.yaml"), "w").write("".join(k8s))
gha = ["name: CI Pipeline\non:\n  push:\n    branches: [main, release, dev]\n  pull_request:\n    branches: [main]\njobs:\n"]
for i in range(600):
    gha.append(f"""  job_{i:04d}:
    name: Build and test shard {i}
    runs-on: ubuntu-24.04
    timeout-minutes: 30
    env:
      RUST_BACKTRACE: "1"
      SHARD_INDEX: "{i}"
      CFLAGS: -O3 -march=x86-64-v3 -DNDEBUG
    steps:
      - name: Checkout repository
        uses: actions/checkout@v4
        with:
          fetch-depth: 1
          submodules: false
      - name: Run shard {i}
        run: |
          set -euo pipefail
          echo "Running shard {i} of 600"
          ./scripts/test.sh --shard {i} --total 600 --jobs 4
          ./scripts/verify.sh --strict
""")
open(os.path.join(out, "gha.yaml"), "w").write("".join(gha))
flow = ["items:\n"]
for i in range(12000):
    flow.append(f"  - {{id: {i}, name: item-{i}, active: {'true' if i%2==0 else 'false'}, score: {i*0.25:.2f}, tags: [alpha, beta, g{i%16}], meta: {{owner: team-{i%7}, region: us-east-{(i%4)+1}}}}}\n")
open(os.path.join(out, "flow.yaml"), "w").write("".join(flow))