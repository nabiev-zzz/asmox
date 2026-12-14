FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential \
       ca-certificates \
       cmake \
       libargon2-dev \
       libdrogon-dev \
       libjsoncpp-dev \
       libpq-dev \
       libssl-dev \
       libsqlite3-dev \
       zlib1g-dev \
       libmariadb-dev \
       libbrotli-dev \
       libhiredis-dev \
       libyaml-cpp-dev \
       uuid-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app

COPY CMakeLists.txt ./
COPY include ./include
COPY src ./src
COPY database ./database

RUN cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build build --parallel 2

ENV PORT=8080
EXPOSE 8080

CMD ["/app/build/asmox-api"]
