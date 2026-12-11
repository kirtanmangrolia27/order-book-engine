# Build and test the engine on Linux, then ship a small runtime image with the benchmark.
FROM gcc:14 AS build
WORKDIR /src
COPY . .
RUN make test && make build/bench LDFLAGS=-static && g++ -std=c++20 -O3 -DNDEBUG -Iinclude -static src/orderbook.cpp bench/bench.cpp -o build/bench

FROM debian:bookworm-slim
COPY --from=build /src/build/bench /usr/local/bin/bench
ENTRYPOINT ["bench"]
CMD ["1000000"]
