# MagmaPay API container.
# Build stage uses the Drogon Framework image (Drogon + deps preinstalled);
# runtime reuses the same base so shared libraries always match.
FROM drogonframework/drogon:latest AS build
WORKDIR /app
COPY . .
RUN cmake -B build -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build -j"$(nproc)"

FROM drogonframework/drogon:latest AS runtime
WORKDIR /app
COPY --from=build /app/build/MagmaPay ./MagmaPay
COPY config.json ./config.json
EXPOSE 5555
CMD ["./MagmaPay"]
